// TextPass owns generation resources and bounded frame-slot text submission.
//
// prepare builds:
//   - the text descriptor set layout (single combined-image-sampler at set 0
//     binding 0, fragment-only)
//   - per-frame text descriptor sets, pre-bound to a placeholder atlas (the
//     1×1 white albedo) so the set is always valid even before a font is
//     loaded; replaced on `setFont`/`setFontFromFile`
//   - per-frame text instance arenas (HostVisible staging + DeviceLocal GPU
//     vertex buffer, sized by `Config::maxTextGlyphsPerFrame × sizeof(TextGlyphInstance)`)
//   - the text pipeline (alpha blend ON, no depth test, CCW front face,
//     32-byte single-binding TextGlyphInstance with procedural quad corners)

#include "TextPass.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Mesh.h"
#include "mgfx/vk/Image.h"
#include "mgfx/FrameOrchestrator.h"
#include "vk/RenderGraph.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

namespace mgfx {

namespace {

std::uint16_t packHalf16(float f) noexcept {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    const std::uint32_t sign = (bits >> 31) & 0x1u;
    std::int32_t exp = static_cast<std::int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
    std::uint32_t mant = (bits & 0x7FFFFFu) + 0x1000u;
    if (mant >= 0x800000u) {
        mant = 0u;
        ++exp;
    }
    if (exp >= 31) {
        return static_cast<std::uint16_t>((sign << 15) | (30u << 10) | 0x3FFu);
    }
    if (exp <= 0) {
        return static_cast<std::uint16_t>(sign << 15);
    }
    return static_cast<std::uint16_t>(
        (sign << 15) | (static_cast<std::uint32_t>(exp) << 10) | (mant >> 13));
}

std::uint16_t packUnorm16(float u) noexcept {
    const float clamped = std::clamp(u, 0.0f, 1.0f);
    return static_cast<std::uint16_t>(clamped * 65535.0f + 0.5f);
}

} // namespace

TextPass::TextPass(vk::Context* ctx, vk::DescriptorAllocator* descAlloc, vk::Image* whiteAlbedo, const TextPassConfig& cfg)
    : m_ctx(ctx), m_descAlloc(descAlloc), m_whiteAlbedo(whiteAlbedo), m_cfg(cfg) {
    if (!m_ctx || !m_descAlloc || !m_whiteAlbedo || m_cfg.framesInFlight == 0 ||
        m_cfg.maxTextGlyphsPerFrame == 0 || m_cfg.maxTextBytesPerFrame == 0 ||
        m_cfg.maxTextCallsPerFrame == 0 || m_cfg.colorFormat == VK_FORMAT_UNDEFINED ||
        !isValidMsaaSampleCount(static_cast<std::uint32_t>(m_cfg.sampleCount))) {
        throw std::invalid_argument("TextPass requires a complete bounded generation contract");
    }
    const VkDeviceSize arenaBytes =
        static_cast<VkDeviceSize>(m_cfg.maxTextGlyphsPerFrame) * sizeof(vk::TextGlyphInstance);
    if (arenaBytes > std::numeric_limits<std::size_t>::max()) {
        throw std::invalid_argument("TextPass glyph arena exceeds host addressable bytes");
    }
}

TextPass::~TextPass() {
    cleanup();
}

void TextPass::cleanup() {
    m_preparationAttempted = true;
    m_shaderArtifacts = {};
    m_textSets.clear();
    discardPreparedPipelineFormats();
    m_textPipeline.reset();
    m_textArenas.clear();
    m_font.reset();
    m_textGlyphCount = 0;
    m_batches.clear();
    if (m_ctx && m_textSetLayout) {
        vkDestroyDescriptorSetLayout(m_ctx->device().logical(), m_textSetLayout, nullptr);
        m_textSetLayout = VK_NULL_HANDLE;
    }
}

std::unique_ptr<vk::Pipeline> TextPass::createPipeline(
    VkFormat colorFormat, VkFormat depthFormat, CommittedShaderArtifacts* artifacts) const {
    vk::Pipeline::CreateInfo pci{};
    pci.vertexShaderPath   = "shaders/text.vert.spv";
    pci.fragmentShaderPath = "shaders/text.frag.spv";
    pci.colorFormat        = colorFormat;
    pci.depthFormat        = depthFormat;
    pci.rasterizationSamples = m_cfg.sampleCount;
    pci.fragmentDensityMapAttachment = m_cfg.fragmentDensityMap;
    pci.viewMask           = m_cfg.viewMask;
    pci.depthTest          = false;
    pci.depthWrite         = false;
    pci.cullMode           = VK_CULL_MODE_NONE;
    pci.frontFace          = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    // Coverage-over preserves an opaque presentation image through the empty
    // texels of every glyph quad, including in exported RGBA captures.
    pci.blendMode          = vk::Pipeline::BlendMode::StraightAlphaOver;
    pci.vertexInput        = vk::textVertexInputDescription();
    pci.pushConstantSize   = sizeof(pbr::TextPushConstantBlock);
    pci.pushConstantStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pci.setLayouts         = { m_textSetLayout };
    if (artifacts) {
        artifacts->pipelineCount = 1;
        artifacts->paths = {pci.vertexShaderPath, pci.fragmentShaderPath};
        std::sort(artifacts->paths.begin(), artifacts->paths.end());
        artifacts->paths.erase(std::unique(artifacts->paths.begin(), artifacts->paths.end()),
                               artifacts->paths.end());
    }
    return std::make_unique<vk::Pipeline>(*m_ctx, pci);
}

void TextPass::prepare() {
    if (!m_cfg.enabled) return;
    if (m_preparationAttempted) {
        throw std::logic_error("TextPass preparation already attempted or cleaned up");
    }
    m_preparationAttempted = true;

    auto dev = m_ctx->device().logical();

    m_textSetLayout = vk::DescriptorSetLayoutBuilder()
        .addBinding(pbr::kTextAtlasBinding,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    VK_SHADER_STAGE_FRAGMENT_BIT)
        .build(dev);

    m_textSets.resize(m_cfg.framesInFlight);
    for (std::uint32_t i = 0; i < m_cfg.framesInFlight; ++i) {
        m_textSets[i] = m_descAlloc->allocateOwned(m_textSetLayout);
        VkDescriptorImageInfo ii = m_whiteAlbedo->descriptorInfo();
        VkWriteDescriptorSet w{};
        w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet          = m_textSets[i].get();
        w.dstBinding      = pbr::kTextAtlasBinding;
        w.descriptorCount = 1;
        w.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo      = &ii;
        vkUpdateDescriptorSets(dev, 1, &w, 0, nullptr);
    }

    const VkDeviceSize cap = static_cast<VkDeviceSize>(m_cfg.maxTextGlyphsPerFrame)
                              * sizeof(vk::TextGlyphInstance);
    m_textArenas.resize(m_cfg.framesInFlight);
    m_batches.reserve(m_cfg.maxTextGlyphsPerFrame);
    for (auto& a : m_textArenas) {
        a.buf = std::make_unique<vk::Buffer>(*m_ctx, cap,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
            vk::BufferLocation::HostVisible);
        a.gpuBuf = std::make_unique<vk::Buffer>(*m_ctx, cap,
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            vk::BufferLocation::DeviceLocal);
        a.byteOffset     = 0;
        a.capacity       = cap;
        a.glyphCount     = 0;
        a.callCount      = 0;
        a.inputByteCount = 0;
        a.gpuUploaded    = false;
        a.batches.reserve(m_cfg.maxTextGlyphsPerFrame);
    }

    CommittedShaderArtifacts artifacts;
    m_textPipeline = createPipeline(m_cfg.colorFormat, m_cfg.depthFormat, &artifacts);

    if (m_cfg.fontPath) {
        setFontFromFile(m_cfg.fontPath, m_cfg.fontPixelHeight, m_cfg.fontAtlasSize);
    }
    m_shaderArtifacts = std::move(artifacts);
}

CommittedShaderArtifacts TextPass::shaderArtifacts() const {
    return m_shaderArtifacts;
}

void TextPass::preparePipelineFormats(VkFormat colorFormat, VkFormat depthFormat) {
    discardPreparedPipelineFormats();
    if (colorFormat == VK_FORMAT_UNDEFINED) {
        throw std::invalid_argument("TextPass::preparePipelineFormats requires a concrete color format");
    }
    if (colorFormat == m_cfg.colorFormat && depthFormat == m_cfg.depthFormat) return;
    m_pendingTextPipeline = createPipeline(colorFormat, depthFormat);
    m_pendingColorFormat = colorFormat;
    m_pendingDepthFormat = depthFormat;
}

void TextPass::commitPreparedPipelineFormats() noexcept {
    if (m_pendingColorFormat == VK_FORMAT_UNDEFINED) return;
    m_textPipeline = std::move(m_pendingTextPipeline);
    m_cfg.colorFormat = m_pendingColorFormat;
    m_cfg.depthFormat = m_pendingDepthFormat;
    m_pendingColorFormat = VK_FORMAT_UNDEFINED;
    m_pendingDepthFormat = VK_FORMAT_UNDEFINED;
}

void TextPass::discardPreparedPipelineFormats() noexcept {
    m_pendingTextPipeline.reset();
    m_pendingColorFormat = VK_FORMAT_UNDEFINED;
    m_pendingDepthFormat = VK_FORMAT_UNDEFINED;
}

void TextPass::prepareColorFormat(VkFormat colorFormat) {
    if (colorFormat == VK_FORMAT_UNDEFINED) {
        throw std::invalid_argument("TextPass::prepareColorFormat requires a concrete color format");
    }
    preparePipelineFormats(colorFormat, m_cfg.depthFormat);
}

void TextPass::commitPreparedColorFormat() noexcept {
    commitPreparedPipelineFormats();
}

void TextPass::discardPreparedColorFormat() noexcept {
    discardPreparedPipelineFormats();
}

void TextPass::writeTextDescriptorsForFont() {
    if (!m_font || m_textSets.empty()) return;
    auto dev = m_ctx->device().logical();
    const auto fontInfo = m_font->image().descriptorInfo();
    for (const auto& set : m_textSets) {
        VkDescriptorImageInfo ii = fontInfo;
        VkWriteDescriptorSet w{};
        w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet          = set.get();
        w.dstBinding      = pbr::kTextAtlasBinding;
        w.descriptorCount = 1;
        w.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo      = &ii;
        vkUpdateDescriptorSets(dev, 1, &w, 0, nullptr);
    }
}

void TextPass::setFont(std::span<const std::byte> ttfBytes,
                      float pixelHeight,
                      std::uint32_t atlasSize) {
    if (!m_textPipeline) return;
    // Bake privately first, keeping the accepted atlas and descriptors intact
    // if decoding, allocation or upload fails. Replacement is a cold path:
    // all submitted descriptor users must retire before their bindings change.
    auto candidate = std::make_unique<vk::FontAtlas>(*m_ctx, ttfBytes, pixelHeight, atlasSize);
    if (m_font) {
        const VkResult result = m_ctx->device().waitIdleChecked();
        if (result != VK_SUCCESS) {
            throw vk::VulkanError("TextPass: font replacement could not retire GPU work", result);
        }
    }
    auto previous = std::move(m_font);
    m_font = std::move(candidate);
    writeTextDescriptorsForFont();
    // `previous` remains alive until no text descriptor refers to its atlas.
}

void TextPass::setFontFromFile(const char* path,
                              float pixelHeight,
                              std::uint32_t atlasSize) {
    auto bytes = vk::readTtfFile(path);
    setFont(bytes, pixelHeight, atlasSize);
}

std::size_t TextPass::frameSlotIndex(std::uint32_t frameIndex) const {
    if (frameIndex >= m_cfg.framesInFlight) {
        throw std::out_of_range("TextPass frame slot exceeds the generation contract");
    }
    if (!m_textPipeline ||
        m_textArenas.size() != m_cfg.framesInFlight || m_textSets.size() != m_cfg.framesInFlight) {
        throw std::logic_error("TextPass generation is incomplete");
    }
    return frameIndex;
}

void TextPass::resetPerFrame(std::uint32_t frameIndex) {
    auto& arena = m_textArenas.at(frameSlotIndex(frameIndex));
    arena.byteOffset     = 0;
    arena.glyphCount     = 0;
    arena.callCount      = 0;
    arena.inputByteCount = 0;
    arena.gpuUploaded    = false;
    arena.batches.clear();
    m_textGlyphCount = 0;
    m_batches.clear();
}

void TextPass::emitTextGlyphs(std::uint32_t       frameIndex,
                             std::string_view    text,
                             math::vec2          anchorPx,
                             float               pxSize,
                             const math::vec4&   color,
                             VkExtent2D          fbExtent,
                             text_overlay::Scope scope,
                             std::uint32_t       viewSlot) {
    if (!m_font) {
        throw std::runtime_error("TextPass::emitTextGlyphs: no font loaded");
    }
    if (text.empty() || fbExtent.width == 0 || fbExtent.height == 0) return;
    if (!std::isfinite(anchorPx.x) || !std::isfinite(anchorPx.y) || !std::isfinite(pxSize) ||
        !std::isfinite(color.x) || !std::isfinite(color.y) || !std::isfinite(color.z) || !std::isfinite(color.w)) {
        throw std::invalid_argument("TextPass::emitTextGlyphs: nonfinite input");
    }

    auto& arena = m_textArenas.at(frameSlotIndex(frameIndex));
    if (arena.gpuUploaded) {
        throw std::logic_error("TextPass: glyph emission after upload");
    }
    if (arena.glyphCount > m_cfg.maxTextGlyphsPerFrame ||
        arena.inputByteCount > m_cfg.maxTextBytesPerFrame || arena.byteOffset > arena.capacity ||
        arena.byteOffset != static_cast<VkDeviceSize>(arena.glyphCount) * sizeof(vk::TextGlyphInstance)) {
        throw std::logic_error("TextPass text arena admission state is inconsistent");
    }
    if (arena.callCount >= m_cfg.maxTextCallsPerFrame) {
        throw std::runtime_error("TextPass::emitTextGlyphs: per-frame call budget exhausted");
    }
    if (text.size() > m_cfg.maxTextBytesPerFrame - arena.inputByteCount) {
        throw std::runtime_error("TextPass::emitTextGlyphs: per-frame input byte budget exhausted");
    }

    // Single-pass glyph layout & emission: each character performs at most one
    // m_font->glyph(cp) lookup. Arena counters (byteOffset, glyphCount,
    // inputByteCount, callCount) are published only after the entire string
    // succeeds, so any budget/capacity exception leaves the arena state intact.
    const auto first = arena.glyphCount;
    const auto remainingGlyphs = m_cfg.maxTextGlyphsPerFrame - arena.glyphCount;
    text_overlay::Bounds bounds{1.0e9f, 1.0e9f, -1.0e9f, -1.0e9f};
    const float fbW = static_cast<float>(fbExtent.width);
    const float fbH = static_cast<float>(fbExtent.height);
    const float invHalfFbW = 2.0f / fbW;
    const float invHalfFbH = 2.0f / fbH;
    const float scale = (pxSize > 0.0f) ? (pxSize / m_font->pixelHeight()) : 1.0f;
    const float ascent     = m_font->ascent()     * scale;
    const float lineHeight = m_font->lineHeight() * scale;
    const std::uint16_t packedColor[4] = {
        packHalf16(color.x),
        packHalf16(color.y),
        packHalf16(color.z),
        packHalf16(color.w),
    };

    float cursorX = anchorPx.x;
    float cursorY = anchorPx.y;
    auto* dst = (arena.buf != nullptr)
        ? static_cast<std::uint8_t*>(arena.buf->mapped())
        : nullptr;
    VkDeviceSize writeOffset = arena.byteOffset;
    std::uint32_t glyphDemand = 0;

    for (char ch : text) {
        const auto cp = static_cast<std::uint32_t>(static_cast<unsigned char>(ch));
        if (cp == '\n') {
            cursorX = anchorPx.x;
            cursorY += lineHeight;
            continue;
        }
        const auto& g = m_font->glyph(cp);

        const float baselineY = cursorY + ascent;
        const float px0 = cursorX   + g.xoff * scale;
        const float py0 = baselineY + g.yoff * scale;
        const float px1 = px0 + g.quadW * scale;
        const float py1 = py0 + g.quadH * scale;
        if (!std::isfinite(px0) || !std::isfinite(py0) ||
            !std::isfinite(px1) || !std::isfinite(py1)) {
            throw std::invalid_argument("TextPass::emitTextGlyphs: glyph geometry overflow");
        }

        if (g.quadW > 0.0f && g.quadH > 0.0f) {
            if (px1 <= 0.0f || py1 <= 0.0f || px0 >= fbW || py0 >= fbH) {
                cursorX += g.xadvance * scale;
                continue;
            }
            if (glyphDemand == remainingGlyphs) {
                throw std::runtime_error("TextPass::emitTextGlyphs: per-frame glyph budget exhausted");
            }
            ++glyphDemand;

            bounds.minX = std::min(bounds.minX, px0);
            bounds.minY = std::min(bounds.minY, py0);
            bounds.maxX = std::max(bounds.maxX, px1);
            bounds.maxY = std::max(bounds.maxY, py1);

            if (dst != nullptr && writeOffset + sizeof(vk::TextGlyphInstance) <= arena.capacity) {
                vk::TextGlyphInstance inst{};
                inst.ndcRect = math::vec4(
                    px0 * invHalfFbW - 1.0f,
                    py0 * invHalfFbH - 1.0f,
                    px1 * invHalfFbW - 1.0f,
                    py1 * invHalfFbH - 1.0f);
                inst.uvRectUnorm[0] = packUnorm16(g.u0);
                inst.uvRectUnorm[1] = packUnorm16(g.v0);
                inst.uvRectUnorm[2] = packUnorm16(g.u1);
                inst.uvRectUnorm[3] = packUnorm16(g.v1);
                inst.colorHalf[0]   = packedColor[0];
                inst.colorHalf[1]   = packedColor[1];
                inst.colorHalf[2]   = packedColor[2];
                inst.colorHalf[3]   = packedColor[3];

                std::memcpy(dst + writeOffset, &inst, sizeof(inst));
            }
            writeOffset += sizeof(vk::TextGlyphInstance);
        }
        cursorX += g.xadvance * scale;
    }

    if (writeOffset > arena.capacity) {
        throw std::runtime_error("TextPass::emitTextGlyphs: instance arena capacity exhausted");
    }
    if (dst == nullptr) {
        throw std::logic_error("TextPass text arena is not mapped");
    }

    // Font lookup/layout is non-throwing and stable on the owner thread. Publish
    // the accepted call only after its complete stream has been written.
    arena.byteOffset = writeOffset;
    arena.glyphCount += glyphDemand;
    arena.inputByteCount += text.size();
    ++arena.callCount;
    m_textGlyphCount = arena.glyphCount;
    if (glyphDemand > 0) {
        const Batch batch{scope, viewSlot, first, glyphDemand, fbExtent, bounds};
        arena.batches.push_back(batch);
        m_batches.push_back(batch);
    }
}

void TextPass::emitOverlayRect(std::uint32_t frameIndex, math::vec2 originPx,
                               math::vec2 sizePx, const math::vec4& color,
                               VkExtent2D fbExtent,
                               text_overlay::Scope scope,
                               std::uint32_t viewSlot) {
    if (fbExtent.width == 0 || fbExtent.height == 0) return;
    if (!std::isfinite(originPx.x) || !std::isfinite(originPx.y) ||
        !std::isfinite(sizePx.x) || !std::isfinite(sizePx.y) ||
        !std::isfinite(color.x) || !std::isfinite(color.y) ||
        !std::isfinite(color.z) || !std::isfinite(color.w))
        throw std::invalid_argument("TextPass::emitOverlayRect: nonfinite input");
    if (sizePx.x <= 0.0f || sizePx.y <= 0.0f) return;
    const float x1 = originPx.x + sizePx.x;
    const float y1 = originPx.y + sizePx.y;
    if (!std::isfinite(x1) || !std::isfinite(y1))
        throw std::invalid_argument("TextPass::emitOverlayRect: geometry overflow");
    const float width = static_cast<float>(fbExtent.width);
    const float height = static_cast<float>(fbExtent.height);
    if (x1 <= 0.0f || y1 <= 0.0f || originPx.x >= width || originPx.y >= height) return;
    const float left = std::clamp(originPx.x, 0.0f, width);
    const float top = std::clamp(originPx.y, 0.0f, height);
    const float right = std::clamp(x1, 0.0f, width);
    const float bottom = std::clamp(y1, 0.0f, height);
    if (right <= left || bottom <= top) return;

    auto& arena = m_textArenas.at(frameSlotIndex(frameIndex));
    if (arena.gpuUploaded) throw std::logic_error("TextPass: overlay emission after upload");
    if (arena.glyphCount > m_cfg.maxTextGlyphsPerFrame ||
        arena.inputByteCount > m_cfg.maxTextBytesPerFrame || arena.byteOffset > arena.capacity ||
        arena.byteOffset != static_cast<VkDeviceSize>(arena.glyphCount) * sizeof(vk::TextGlyphInstance))
        throw std::logic_error("TextPass text arena admission state is inconsistent");
    if (arena.callCount >= m_cfg.maxTextCallsPerFrame ||
        arena.glyphCount >= m_cfg.maxTextGlyphsPerFrame ||
        arena.capacity - arena.byteOffset < sizeof(vk::TextGlyphInstance))
        throw std::runtime_error("TextPass::emitOverlayRect: per-frame budget exhausted");
    if (!arena.buf || !arena.buf->mapped())
        throw std::logic_error("TextPass text arena is not mapped");

    // Atlas coordinates are UNORM; all-zero encodes the solid-rectangle
    // sentinel decoded to negative coordinates by text.vert.
    vk::TextGlyphInstance inst{};
    inst.ndcRect = math::vec4(left / width * 2.0f - 1.0f,
                              top / height * 2.0f - 1.0f,
                              right / width * 2.0f - 1.0f,
                              bottom / height * 2.0f - 1.0f);
    inst.colorHalf[0] = packHalf16(color.x);
    inst.colorHalf[1] = packHalf16(color.y);
    inst.colorHalf[2] = packHalf16(color.z);
    inst.colorHalf[3] = packHalf16(color.w);
    std::memcpy(static_cast<std::uint8_t*>(arena.buf->mapped()) + arena.byteOffset,
                &inst, sizeof(inst));
    const Batch batch{scope, viewSlot, arena.glyphCount, 1, fbExtent,
                      {left, top, right, bottom}};
    arena.byteOffset += sizeof(inst);
    ++arena.glyphCount;
    ++arena.callCount;
    m_textGlyphCount = arena.glyphCount;
    arena.batches.push_back(batch);
    m_batches.push_back(batch);
}

bool TextPass::hasGlyphs(std::uint32_t frameIndex) const {
    if (!m_cfg.enabled) return false;
    return m_textArenas.at(frameSlotIndex(frameIndex)).glyphCount > 0;
}

// ============================================================================
// [EDUCATIONAL: Subpass-Style Dynamic Rendering Overlay Fusion]
// ----------------------------------------------------------------------------
// Hardware Rationale:
//   When rendering a 2D HUD / text overlay onto the swapchain or OpenXR eye
//   image, opening a second vkCmdBeginRendering pass with VK_ATTACHMENT_LOAD_OP_LOAD
//   forces a tile-based GPU (Adreno 740 on Meta Quest 3) to flush the entire
//   tonemapped color attachment from on-chip GMEM to external DRAM after
//   PostProcess, and then reload every tile from DRAM just to blend a few
//   hundred glyph pixels.
//
// Methodical Solution:
//   `recordCommands()` emits only the pipeline state, descriptor bindings, and
//   instanced procedural-quad draw inside an ALREADY-ACTIVE `vkCmdBeginRendering`
//   scope opened by `PostProcessPass::executeView()` or `ScenePass`. Because both
//   pipelines target the identical color attachment format, the hardware
//   alpha-blends glyphs directly against the on-chip tile color register before
//   a single consolidated `VK_ATTACHMENT_STORE_OP_STORE`.
// ============================================================================
void TextPass::recordCommands(VkCommandBuffer cmd, std::uint32_t frameIndex,
                              VkExtent2D targetExtent, VkOffset2D targetOffset,
                              bool setViewport, std::uint32_t viewSlot,
                              bool sameDesktopTarget) const {
    if (!m_cfg.enabled) return;
    const auto slot = frameSlotIndex(frameIndex);
    const auto& arena = m_textArenas.at(slot);
    if (arena.glyphCount == 0) return;

    m_textPipeline->bind(cmd);
    // Each batch may have a different packed coordinate domain and clip. Even
    // when the caller has already set a viewport, install the planned state for
    // every admitted batch instead of inheriting an unrelated rectangle.
    (void)setViewport;

    VkDescriptorSet ts = m_textSets[slot].get();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            m_textPipeline->layout(),
                            0, 1, &ts, 0, nullptr);

    pbr::TextPushConstantBlock tpc{};
    tpc.gammaPow = 1.0f;
    tpc.activeViewMask = 0xFFFFFFFFu;
    vkCmdPushConstants(cmd, m_textPipeline->layout(),
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, sizeof(tpc), &tpc);

    VkBuffer ibo = (arena.gpuUploaded && arena.gpuBuf) ? arena.gpuBuf->handle() : arena.buf->handle();
    constexpr VkDeviceSize vertexOffset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &ibo, &vertexOffset);

    const text_overlay::Rect viewRect{targetOffset.x, targetOffset.y, targetExtent.width, targetExtent.height};
    for (const auto& batch : arena.batches) {
        const auto p = text_overlay::playback(
            batch.scope, batch.viewSlot, viewSlot,
            batch.extent.width, batch.extent.height, batch.bounds, viewRect, sameDesktopTarget);
        if (!p) continue;
        const auto& v = p->viewport;
        VkViewport viewport{static_cast<float>(v.x), static_cast<float>(v.y),
                            static_cast<float>(v.width), static_cast<float>(v.height), 0.0f, 1.0f};
        VkRect2D scissor{{p->scissor.x, p->scissor.y}, {p->scissor.width, p->scissor.height}};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        vkCmdDraw(cmd, 6, batch.count, 0, batch.first);
    }
}

void TextPass::recordMultiviewStereoCommands(VkCommandBuffer cmd, std::uint32_t frameIndex,
                                             VkExtent2D leftExtent, VkOffset2D leftOffset,
                                             VkExtent2D rightExtent, VkOffset2D rightOffset) const {
    if (!m_cfg.enabled || !m_textPipeline) return;
    const auto slot = frameSlotIndex(frameIndex);
    const auto& arena = m_textArenas.at(slot);
    if (arena.glyphCount == 0 || arena.batches.empty()) return;

    m_textPipeline->bind(cmd);
    VkDescriptorSet ts = m_textSets[slot].get();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            m_textPipeline->layout(),
                            0, 1, &ts, 0, nullptr);

    VkBuffer vbo = (arena.gpuUploaded && arena.gpuBuf) ? arena.gpuBuf->handle() : arena.buf->handle();
    constexpr VkDeviceSize vertexOffset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vbo, &vertexOffset);

    const std::array<std::pair<VkExtent2D, VkOffset2D>, 2> eyeRects{{
        {leftExtent, leftOffset},
        {rightExtent, rightOffset},
    }};
    for (std::uint32_t eye = 0u; eye < 2u; ++eye) {
        const auto [eyeExtent, eyeOffset] = eyeRects[eye];
        const text_overlay::Rect viewRect{eyeOffset.x, eyeOffset.y, eyeExtent.width, eyeExtent.height};
        bool pushedEye = false;
        for (const auto& batch : arena.batches) {
            const auto p = text_overlay::playback(
                batch.scope, batch.viewSlot, eye,
                batch.extent.width, batch.extent.height, batch.bounds, viewRect, false);
            if (!p) continue;
            if (!pushedEye) {
                pbr::TextPushConstantBlock tpc{};
                tpc.gammaPow = 1.0f;
                tpc.activeViewMask = 1u << eye;
                vkCmdPushConstants(cmd, m_textPipeline->layout(),
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                                   0, sizeof(tpc), &tpc);
                pushedEye = true;
            }
            const auto& v = p->viewport;
            VkViewport viewport{static_cast<float>(v.x), static_cast<float>(v.y),
                                static_cast<float>(v.width), static_cast<float>(v.height), 0.0f, 1.0f};
            VkRect2D scissor{{p->scissor.x, p->scissor.y}, {p->scissor.width, p->scissor.height}};
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            vkCmdDraw(cmd, 6, batch.count, 0, batch.first);
        }
    }
}

void TextPass::execute(const vk::FrameContext& fc) {
    executeView(fc.cmd, fc.frameIndex, fc.swapchainImageView, fc.extent);
}

void TextPass::executeView(const vk::FrameContext& fc, VkImageView targetImageView,
                           VkExtent2D targetExtent, VkOffset2D targetOffset,
                           std::uint32_t viewSlot, bool sameDesktopTarget) {
    executeView(fc.cmd, fc.frameIndex, targetImageView, targetExtent, targetOffset, viewSlot, sameDesktopTarget);
}

void TextPass::executeView(VkCommandBuffer cmd, std::uint32_t frameIndex,
                           VkImageView targetImageView, VkExtent2D targetExtent,
                           VkOffset2D targetOffset, std::uint32_t viewSlot,
                           bool sameDesktopTarget) const {
    if (!hasGlyphs(frameIndex) || targetExtent.width == 0 || targetExtent.height == 0) return;
    if (m_cfg.depthFormat != VK_FORMAT_UNDEFINED || m_cfg.sampleCount != VK_SAMPLE_COUNT_1_BIT) {
        throw std::logic_error("in-scene text must use recordCommands inside its matching scope");
    }

    const auto slot = frameSlotIndex(frameIndex);
    const auto& arena = m_textArenas.at(slot);
    const text_overlay::Rect viewRect{targetOffset.x, targetOffset.y, targetExtent.width, targetExtent.height};
    const auto plan = [&](const Batch& batch) {
        return text_overlay::playback(batch.scope, batch.viewSlot, viewSlot,
            batch.extent.width, batch.extent.height, batch.bounds, viewRect, sameDesktopTarget);
    };
    std::optional<text_overlay::Rect> unionRect;
    for (const auto& batch : arena.batches) {
        const auto p = plan(batch);
        if (!p) continue;
        const auto r = p->scissor;
        if (!unionRect) { unionRect = r; continue; }
        const auto x = std::min(unionRect->x, r.x), y = std::min(unionRect->y, r.y);
        const auto right = std::max<std::int64_t>(std::int64_t(unionRect->x) + unionRect->width,
                                                  std::int64_t(r.x) + r.width);
        const auto bottom = std::max<std::int64_t>(std::int64_t(unionRect->y) + unionRect->height,
                                                   std::int64_t(r.y) + r.height);
        unionRect = text_overlay::Rect{x, y, static_cast<std::uint32_t>(right - x), static_cast<std::uint32_t>(bottom - y)};
    }
    if (!unionRect) return;

    const VkDeviceSize activeBytes = static_cast<VkDeviceSize>(arena.glyphCount) * sizeof(vk::TextGlyphInstance);
    if (arena.gpuBuf && !arena.gpuUploaded) {
        VkBufferCopy copyRegion{};
        copyRegion.size = activeBytes;
        vkCmdCopyBuffer(cmd, arena.buf->handle(), arena.gpuBuf->handle(), 1, &copyRegion);
        VkBufferMemoryBarrier2 barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.buffer = arena.gpuBuf->handle();
        barrier.size = activeBytes;
        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.bufferMemoryBarrierCount = 1;
        dep.pBufferMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(cmd, &dep);
        arena.gpuUploaded = true;
    }

    VkRect2D renderArea{{unionRect->x, unionRect->y}, {unionRect->width, unionRect->height}};
    VkRenderingAttachmentInfo textAtt{};
    textAtt.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    textAtt.imageView   = targetImageView;
    textAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    textAtt.loadOp      = VK_ATTACHMENT_LOAD_OP_LOAD;
    textAtt.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri{};
    ri.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
    ri.renderArea           = renderArea;
    ri.layerCount           = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments    = &textAtt;
    vkCmdBeginRendering(cmd, &ri);

    recordCommands(cmd, frameIndex, targetExtent, targetOffset, true, viewSlot, sameDesktopTarget);

    vkCmdEndRendering(cmd);
}

void TextPass::validate(std::vector<std::string>& failures) const {
    if (!m_textPipeline) {
        failures.push_back("TextPass pipeline missing");
    }
}

void TextPass::registerPasses(vk::RenderGraph& graph, const vk::FrameContext& fc, const FrameViewContext& view) {
    if (!hasGlyphs(fc.frameIndex)) return;

    auto builder = graph.addPass(view.names->nameTextOverlay);
    if (view.resources.target != vk::kInvalidResourceID) {
        builder.write(view.resources.target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT);
    } else {
        builder.write(view.names->nameTarget, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                      VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT);
    }
    builder.execute([this, frameIndex = fc.frameIndex, targetImageView = view.targetImageView,
                     extent = view.extent, offset = view.offset,
                     viewSlot = view.resourceViewSlot, sameDesktopTarget = !view.useXR](VkCommandBuffer cmd) {
        this->executeView(cmd, frameIndex, targetImageView, extent, offset, viewSlot, sameDesktopTarget);
    }).build();
}

} // namespace mgfx
