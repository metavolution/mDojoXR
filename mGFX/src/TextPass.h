#pragma once

#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/Font.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Mesh.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/math/Types.h"
#include "mgfx/IRenderPass.h"
#include "mgfx/CommittedShaderArtifacts.h"

#include <vector>
#include <cstddef>
#include <memory>
#include <string_view>
#include <span>
#include "mgfx/TextPassConfig.h"
#include "mgfx/FrameRenderTypes.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "TextOverlayLayout.h"

namespace mgfx {
namespace vk { class RenderGraph; }

class TextPass : public IRenderPass {
public:
    TextPass(vk::Context* ctx, vk::DescriptorAllocator* descAlloc, vk::Image* whiteAlbedo, const TextPassConfig& cfg);
    ~TextPass() override;

    // Disabled preparation is a no-op. An enabled owner allows one native
    // preparation attempt, including partial failures; create a new owner to
    // retry. Cleanup is idempotent and closes the owner to preparation. The
    // caller must retire GPU users before cleanup or destruction, and keep the
    // borrowed context, allocator and white atlas alive through that point.
    void prepare() override;
    void cleanup() override;
    void validate(std::vector<std::string>& failures) const override;

    // Cold snapshot of the accepted native pipeline's module requirements.
    [[nodiscard]] CommittedShaderArtifacts shaderArtifacts() const;
    [[nodiscard]] bool hasCommittedShaderArtifacts() const noexcept {
        return m_shaderArtifacts.pipelineCount != 0;
    }

    // This overlay writes directly to the presentation image, so its dynamic
    // rendering pipeline matches the active color/depth scope and is staged by Engine.
    void preparePipelineFormats(VkFormat colorFormat, VkFormat depthFormat);
    void commitPreparedPipelineFormats() noexcept;
    void discardPreparedPipelineFormats() noexcept;
    void prepareColorFormat(VkFormat colorFormat);
    void commitPreparedColorFormat() noexcept;
    void discardPreparedColorFormat() noexcept;

    // Cold, owner-thread operation: the caller must not be recording a frame.
    // Replacement retires submitted GPU work before rebinding descriptors.
    void setFont(std::span<const std::byte> ttfBytes, float pixelHeight, std::uint32_t atlasSize);
    void setFontFromFile(const char* path, float pixelHeight, std::uint32_t atlasSize);

    // Engine calls this after retirement and before collection. Offset and all
    // admission counters belong to the same slot; recording starts at offset 0.
    void resetPerFrame(std::uint32_t frameIndex);
    void emitTextGlyphs(std::uint32_t frameIndex, std::string_view text, math::vec2 anchorPx,
                        float pxSize, const math::vec4& color, VkExtent2D fbExtent,
                        text_overlay::Scope scope = text_overlay::Scope::OutputGlobal,
                        std::uint32_t viewSlot = 0);
    void emitOverlayRect(std::uint32_t frameIndex, math::vec2 originPx, math::vec2 sizePx,
                         const math::vec4& color, VkExtent2D fbExtent,
                         text_overlay::Scope scope = text_overlay::Scope::OutputGlobal,
                         std::uint32_t viewSlot = 0);
    [[nodiscard]] bool hasGlyphs(std::uint32_t frameIndex) const;
    // Retained for caller compatibility: batch playback always installs its
    // planned viewport and scissor, even when setViewport is false.
    void recordCommands(VkCommandBuffer cmd, std::uint32_t frameIndex,
                        VkExtent2D targetExtent, VkOffset2D targetOffset = {0, 0},
                        bool setViewport = true, std::uint32_t viewSlot = 0,
                        bool sameDesktopTarget = true) const;
    void recordMultiviewStereoCommands(VkCommandBuffer cmd, std::uint32_t frameIndex,
                                       VkExtent2D leftExtent, VkOffset2D leftOffset,
                                       VkExtent2D rightExtent, VkOffset2D rightOffset) const;
    void execute(const vk::FrameContext& fc) override;
    void executeView(VkCommandBuffer cmd, std::uint32_t frameIndex, VkImageView targetImageView,
                     VkExtent2D targetExtent, VkOffset2D targetOffset = {0, 0},
                     std::uint32_t viewSlot = 0, bool sameDesktopTarget = true) const;
    void executeView(const vk::FrameContext& fc, VkImageView targetImageView, VkExtent2D targetExtent,
                     VkOffset2D targetOffset = {0, 0}, std::uint32_t viewSlot = 0,
                     bool sameDesktopTarget = true);
    void registerPasses(vk::RenderGraph& graph, const vk::FrameContext& fc, const FrameViewContext& view);

    bool hasFont() const { return m_font != nullptr; }
    [[nodiscard]] RasterPipelineAttachments pipelineAttachments() const noexcept {
        return {m_cfg.colorFormat, m_cfg.depthFormat, m_cfg.sampleCount,
                m_cfg.fragmentDensityMap, m_cfg.viewMask};
    }
    vk::FontAtlas* font() const { return m_font.get(); }

private:
    [[nodiscard]] std::unique_ptr<vk::Pipeline> createPipeline(
        VkFormat colorFormat, VkFormat depthFormat, CommittedShaderArtifacts* artifacts = nullptr) const;
    [[nodiscard]] std::unique_ptr<vk::Pipeline> createPipeline(VkFormat colorFormat) const {
        return createPipeline(colorFormat, m_cfg.depthFormat);
    }
    void writeTextDescriptorsForFont();
    std::size_t frameSlotIndex(std::uint32_t frameIndex) const;

    struct Batch {
        text_overlay::Scope scope;
        std::uint32_t viewSlot, first, count;
        VkExtent2D extent;
        text_overlay::Bounds bounds;
    };

    struct InstanceArena {
        std::unique_ptr<vk::Buffer> buf;
        std::unique_ptr<vk::Buffer> gpuBuf;
        VkDeviceSize                byteOffset     = 0;
        VkDeviceSize                capacity       = 0;
        std::uint32_t               glyphCount     = 0;
        std::uint32_t               callCount      = 0;
        std::size_t                 inputByteCount = 0;
        mutable bool                gpuUploaded    = false;
        std::vector<Batch>          batches;
    };

    vk::Context* m_ctx = nullptr;
    vk::DescriptorAllocator* m_descAlloc = nullptr;
    vk::Image* m_whiteAlbedo = nullptr;
    TextPassConfig m_cfg;
    bool m_preparationAttempted = false;
    CommittedShaderArtifacts m_shaderArtifacts;

    std::unique_ptr<vk::FontAtlas>    m_font;
    VkDescriptorSetLayout             m_textSetLayout = VK_NULL_HANDLE;
    std::unique_ptr<vk::Pipeline>     m_textPipeline;
    std::unique_ptr<vk::Pipeline>     m_pendingTextPipeline;
    VkFormat                          m_pendingColorFormat = VK_FORMAT_UNDEFINED;
    VkFormat                          m_pendingDepthFormat = VK_FORMAT_UNDEFINED;
    std::vector<InstanceArena>        m_textArenas;          // one per frame
    std::uint32_t                     m_textGlyphCount = 0;
    std::vector<Batch>                m_batches;
    // Destroy set owners before the font, layout-dependent pipeline and arenas.
    std::vector<vk::OwnedDescriptorSet> m_textSets;           // one per frame
};

} // namespace mgfx
