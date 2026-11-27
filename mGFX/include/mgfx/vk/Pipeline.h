// mgfx/vk/Pipeline.h — graphics pipeline using Vulkan 1.3 dynamic rendering.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// Phase 1 ships *one* pipeline class. It's intentionally not a full
// builder yet — the parameters that matter for the cube demo are exposed
// in the CreateInfo struct, with sane defaults for everything else.
// Phase 2+ can extend or specialize.
//
// Defaults:
//   - VK_POLYGON_MODE_FILL
//   - VK_CULL_MODE_BACK_BIT, kProjectedFrontFace
//     (CCW for outward-CCW geometry, Y-flipped projection and positive viewport)
//   - VK_COMPARE_OP_LESS, depth test + write enabled
//   - blend disabled (set CreateInfo::alphaBlend = true to enable)
//   - dynamic state: viewport + scissor (no rebuild on resize)
//   - dynamic rendering: VkPipelineRenderingCreateInfo with single color +
//     depth attachment formats
//
// Shader loading: pass paths to compiled SPIR-V (.spv). The CMake build
// produces shaders/*.spv next to the demo binary; the demo passes
// "shaders/mesh.vert.spv" relative to its working directory.
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include <vulkan/vulkan.h>

#include "mgfx/ShaderContentIdentity.h"
#include "mgfx/vk/Mesh.h"  // for VertexInputDescription

namespace mgfx::vk {

// Facing is determined in framebuffer space, not clip space alone. Native GPU
// tests cover desktop/XR and directional/spot shadow projection with positive
// viewport height. A reflected model reverses this convention separately.
inline constexpr VkFrontFace kProjectedFrontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

inline constexpr std::uint64_t kShaderInspectionMaxBytes = 16U * 1024U * 1024U;

// Bounded preflight reader for runtime-selected shader files. Validates the
// SPIR-V container, single exact-stage `main` entry point and SHA-256 identity
// without touching Vulkan. Does not prove driver compilation or descriptor ABI.
[[nodiscard]] ShaderModuleContentIdentity inspectShaderFile(
    const std::string& path, VkShaderStageFlagBits stage);

class Context;

class Pipeline {
public:
    enum class BlendMode : std::uint8_t {
        Opaque,
        StraightAlphaOver,
        PremultipliedAlphaOver,
        Additive,
        AdditiveWithCoverage,
    };

    struct CreateInfo {
        std::string vertexShaderPath;     // path to .spv
        std::string fragmentShaderPath;   // path to .spv
        bool retainShaderContentIdentity = false;
        std::uint64_t maxShaderBytes = std::numeric_limits<std::uint64_t>::max();
        bool retainShaderWords = false;
        // Optional accepted mesh pipeline for narrow fragment literal-edit
        // checks before vkCreateShaderModule.
        const Pipeline* authoringBaseline = nullptr;
        GraphicsShaderContentIdentity expectedShaderContentIdentity{};

        VertexInputDescription vertexInput = vertexInputDescription();

        // Render targets — these MUST match what FrameLoop's FrameContext
        // gives the user. Pull from Swapchain::colorFormat() / depthFormat().
        VkFormat colorFormat = VK_FORMAT_B8G8R8A8_SRGB;
        VkFormat depthFormat = VK_FORMAT_D32_SFLOAT;

        // Phase 3.6 — additional color attachment formats appended after
        // `colorFormat`. Empty = single-attachment pipeline (the historical
        // case). One entry = G-buffer pipeline (HDR + normal target). The
        // pipeline's blend state is replicated across all attachments by
        // default; toggle `maskAdditionalAttachmentsForBlend` to mask
        // those extras when alpha-blending — useful for the translucent
        // mesh pipeline that shares mesh.frag with opaque (which writes
        // both attachments) but should leave the opaque-resolved normals
        // untouched.
        std::vector<VkFormat> additionalColorFormats;
        // When true AND `alphaBlend` is true, the pipeline's
        // `additionalColorFormats` get colorWriteMask = 0 — the shader's
        // outputs at locations >= 1 are silently dropped without
        // corrupting the existing attachment contents. Has no effect for
        // non-blended pipelines (those write all attachments uniformly).
        bool maskAdditionalAttachmentsForBlend = false;

        // Push constant range. Default: 128 bytes, vert+frag visible
        // (covers the canonical mvp + model push block).
        std::uint32_t       pushConstantSize  = 128;
        VkShaderStageFlags  pushConstantStages = VK_SHADER_STAGE_VERTEX_BIT
                                               | VK_SHADER_STAGE_FRAGMENT_BIT;

        // Set layouts. Empty for Phase 1 (push-constant-only). Phase 2+
        // pushes set 0 (view+atmosphere+lights) and set 1 (material).
        std::vector<VkDescriptorSetLayout> setLayouts;

        // Optional caller-owned VkPipelineLayout shared across a pipeline
        // family with identical descriptor-set and push-constant interfaces
        // (e.g., all 20 MeshPass pipelines or ShadowPass opaque/masked sets).
        // When non-null, Pipeline borrows this layout without creating or
        // destroying a duplicate VkPipelineLayout handle.
        VkPipelineLayout sharedLayout = VK_NULL_HANDLE;

        // Specialization constants for the fragment shader.
        const VkSpecializationInfo* fragmentSpecializationInfo = nullptr;
        // Sky uses EQUAL at clear depth; ordinary geometry retains LESS.
        VkCompareOp depthCompareOp = VK_COMPARE_OP_LESS;


        bool alphaBlend = false;
        // Scene HDR alpha carries coverage for background composition. Opt in
        // only on scene over-blends; text/other targets retain source alpha.
        // RGB stays straight-alpha: Cs*As + Cd*(1-As).
        bool accumulateAlphaCoverage = false;
        // Phase 3.0 slice B — additive blend (SRC=ONE, DST=ONE). Used by
        // the bloom upsample chain so the destination mip accumulates the
        // larger-mip contribution onto its own downsampled value. Mutually
        // exclusive with `alphaBlend`; if both are true `alphaBlend` wins.
        bool additiveBlend = false;
        BlendMode blendMode = BlendMode::Opaque;
        VkCullModeFlags cullMode = VK_CULL_MODE_BACK_BIT;

        // Phase 2.1: post pipelines write to a single sRGB attachment with
        // no depth and a CCW full-screen triangle. Knobs:
        //   depthTest=false       → disables depth test + write + treats
        //                            depthFormat=VK_FORMAT_UNDEFINED as
        //                            "no depth attachment" in dynamic
        //                            rendering.
        //   depthWrite=false      → keeps depthTest's compare on but stops
        //                            writes (translucent pass: reads scene
        //                            depth, blends colour, leaves depth
        //                            for the next translucent layer).
        //                            Writes are gated by depthTest as well
        //                            so depthTest=false implies no write.
        //   frontFace             → defaults to the tested projected convention.
        //                            Full-screen/custom-coordinate passes may
        //                            declare their own winding explicitly.
        bool         depthTest  = true;
        bool         depthWrite = true;
        VkFrontFace  frontFace  = kProjectedFrontFace;

        // MSAA rasterization sample count (direct-forward presentation path).
        // Must equal the sample count of every colour/depth attachment the
        // pipeline renders into. 1 = established single-sample behaviour.
        VkSampleCountFlagBits rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        // Coverage from fragment alpha (masked materials under MSAA). Ignored
        // when rasterizationSamples == 1.
        bool alphaToCoverage = false;
        // Dynamic-rendering scope includes a VK_EXT_fragment_density_map
        // attachment (VUID-vkCmdDraw-imageView-06172).
        bool fragmentDensityMapAttachment = false;
        // Dynamic-rendering VK_KHR_multiview bitmask (0 = non-multiview, 0x3u = stereo).
        std::uint32_t viewMask = 0;
    };

    struct ComputeCreateInfo {
        std::string computeShaderPath;

        std::uint32_t       pushConstantSize  = 128;
        VkShaderStageFlags  pushConstantStages = VK_SHADER_STAGE_COMPUTE_BIT;

        std::vector<VkDescriptorSetLayout> setLayouts;

        // Specialization constants for the compute shader.
        const VkSpecializationInfo* computeSpecializationInfo = nullptr;

    };

    Pipeline(Context& ctx, const CreateInfo& info);
    Pipeline(Context& ctx, const ComputeCreateInfo& info);
    ~Pipeline();

    Pipeline(const Pipeline&)            = delete;
    Pipeline& operator=(const Pipeline&) = delete;

    VkPipeline       handle() const noexcept { return m_pipeline;       }
    VkPipelineLayout layout() const noexcept { return m_pipelineLayout; }
    [[nodiscard]] const GraphicsShaderContentIdentity&
    shaderContentIdentity() const noexcept {
        return m_shaderContentIdentity;
    }
    [[nodiscard]] bool hasAuthoringBaseline() const noexcept {
        return !m_vertexShaderWords.empty() && !m_fragmentShaderWords.empty() &&
               m_shaderContentIdentity.valid();
    }

    // Read and validate both candidate stages against the retained accepted
    // words without creating Vulkan objects or mutating this pipeline. The
    // returned identities bind later creation to these exact input bytes.
    [[nodiscard]] GraphicsShaderContentIdentity inspectLiteralReload(
        const std::string& vertexPath, const std::string& fragmentPath,
        std::uint64_t maxShaderBytes) const;

    // Bind only pipeline state. Dynamic viewport/scissor ownership belongs to
    // the render pass that knows the active render rectangle (for example a
    // shadow-atlas tile), so callers that already established those values can
    // change pipelines without accidentally overwriting them.
    void bind(VkCommandBuffer cmd) const noexcept;

    // Program the canonical viewport + scissor rectangle used by most passes.
    // Kept separate from bind() so sub-rect rendering remains caller-owned.
    static void setViewportAndScissor(VkCommandBuffer cmd,
                                      VkExtent2D extent,
                                      VkOffset2D offset = {0, 0}) noexcept;

    // Convenience for simple single-rectangle passes.
    void bindAndSetViewport(VkCommandBuffer cmd, VkExtent2D extent, VkOffset2D offset = {0, 0}) const;

private:
    VkShaderModule loadShader(const std::string& path,
                              VkShaderStageFlagBits stage,
                              ShaderModuleContentIdentity* outIdentity = nullptr,
                              std::uint64_t maxBytes = std::numeric_limits<std::uint64_t>::max(),
                              std::vector<std::uint32_t>* outWords = nullptr,
                              std::span<const std::uint32_t> requiredExactWords = {},
                              std::span<const std::uint32_t> requiredLiteralEditBase = {},
                              const ShaderModuleContentIdentity* expectedIdentity = nullptr) const;

    Context*         m_ctx            = nullptr;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    VkPipeline       m_pipeline       = VK_NULL_HANDLE;
    bool             m_ownsLayout     = true;
    GraphicsShaderContentIdentity m_shaderContentIdentity{};
    std::vector<std::uint32_t> m_vertexShaderWords;
    std::vector<std::uint32_t> m_fragmentShaderWords;
};

[[nodiscard]] VkPipelineLayout createPipelineLayout(
    VkDevice device,
    std::span<const VkDescriptorSetLayout> setLayouts,
    std::uint32_t pushConstantSize = 128,
    VkShaderStageFlags pushConstantStages =
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);

}  // namespace mgfx::vk
