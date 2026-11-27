// mgfx/vk/Image.h — VkImage + VkImageView + VkSampler + memory.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// An Image bundles four resources whose lifetimes are coupled in practice:
//
//     VkImage        — the GPU image
//     VkDeviceMemory — the backing memory (one allocation per Image; Phase 2
//                      may swap in VMA suballocation)
//     VkImageView    — what shaders reference
//     VkSampler      — filtering / wrap state
//
// We bundle the sampler because every place we *use* an image as a texture
// also picks a sampler; separating them is busywork. The (image, sampler)
// pair maps naturally to a `combinedImageSampler` descriptor.
//
// Phase 1.7 ships a simple all-in-one constructor:
//
//     Image(ctx, width, height, format, usage, samplerCreateInfo, hasMips=false)
//
// Plus an `uploadStaged(data, bytes)` helper that:
//   1. uploads bytes to a temporary staging buffer
//   2. transitions image to TRANSFER_DST
//   3. vkCmdCopyBufferToImage
//   4. transitions image to SHADER_READ_ONLY_OPTIMAL
//
// For Phase 2+ texture loading: we'll add stb_image as a vendored header
// and a `loadFromFile()` factory that wraps Image + uploadStaged.
// ───────────────────────────────────────────────────────────────────────────
#pragma once

#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include "mgfx/vk/SamplerState.h"

#include <vulkan/vulkan.h>

namespace mgfx::vk {

class Context;

class Image {
public:
    struct CreateInfo {
        std::uint32_t width  = 1;
        std::uint32_t height = 1;
        std::uint32_t depth  = 1;
        std::uint32_t arrayLayers = 1;
        bool          force2DArrayView = false;
        VkFormat      format = VK_FORMAT_R8G8B8A8_SRGB;
        VkImageUsageFlags usage =
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;

        // Sampler config (sensible defaults for an albedo texture).
        VkFilter             magFilter   = VK_FILTER_LINEAR;
        VkFilter             minFilter   = VK_FILTER_LINEAR;
        VkSamplerMipmapMode  mipmapMode  = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        VkSamplerAddressMode addressU    = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        VkSamplerAddressMode addressV    = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        VkSamplerAddressMode addressW    = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        float                maxAnisotropy = 0.0f;       // 0 = anisotropy disabled
        // When true, allocate the complete chain for the extent unless an
        // explicit count overrides it. `uploadStaged` generates 2D color mips via
        // `vkCmdBlitImage` calls (LINEAR filter, half-resolution per hop).
        // The sampler's `mipmapMode` controls how the GPU filters between
        // mips at sample time — kept LINEAR by default, so sampling at
        // distance reads a properly-filtered down-scaled mip rather than
        // aliasing mip 0. Implies TRANSFER_SRC_BIT usage so the blits can
        // sample the higher mip. Linear blit support is checked before upload.
        bool                 generateMips = false;
        // Non-zero means the caller already knows the complete mip count. It
        // does not imply runtime blit generation; precomputed mip payloads use
        // this with generateMips=false and populate every level explicitly.
        // Must not exceed the complete chain for width/height/depth; a shorter
        // explicit chain is valid. All extent dimensions must be nonzero.
        std::uint32_t        explicitMipLevels = 0;

        // Allocate dedicated memory with OPAQUE_FD export capability. The
        // returned FD is a duplicate owned by the caller/importing API; Image
        // continues to own the VkDeviceMemory allocation itself.
        bool                 exportFd = false;

        // Attachment-only callers can omit the unused sampler and request
        // multisampling. Existing texture callers retain their original defaults.
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        bool                 createSampler = true;
        // Legal only for transient attachments. Prefer an image-compatible lazy
        // memory type, with ordinary device-local backing as the fallback.
        bool                 preferLazyMemory = false;
        // Legal only for 2D single-mip attachment targets when
        // VK_EXT_fragment_density_map is enabled.
        bool                 subsampledAttachment = false;
        // Finite nonnegative sampler LOD ceiling; VK_LOD_CLAMP_NONE retains
        // the previous default. Ignored for attachment-only images without a
        // sampler, but validated consistently for every recipe.
        float                maxLod = VK_LOD_CLAMP_NONE;
        [[nodiscard]] constexpr bool validMaxLod() const noexcept {
            return maxLod >= 0.0f && maxLod <= std::numeric_limits<float>::max();
        }
    };

    Image(Context& ctx, const CreateInfo& info);
    ~Image();
    Image(const Image&)            = delete;
    Image& operator=(const Image&) = delete;

    // Creates a zero-allocation 1-layer VK_IMAGE_VIEW_TYPE_2D view + sampler
    // into `layerIndex` of an owning 2D array Image, keeping `arrayOwner` alive.
    [[nodiscard]] static std::shared_ptr<Image> makeLayer2DView(
        std::shared_ptr<Image> arrayOwner,
        std::uint32_t layerIndex);

    VkImage     handle() const noexcept { return m_image;   }
    VkImageView view()   const noexcept { return m_view;    }
    VkSampler   sampler() const noexcept { return m_sampler; }
    // Accepted scalar state, captured after successful native creation. Null
    // means no sampler or an extension chain this snapshot does not represent.
    [[nodiscard]] const SamplerState* samplerState() const noexcept {
        return m_samplerState ? &*m_samplerState : nullptr;
    }
    VkFormat      format() const noexcept { return m_info.format; }
    VkImageAspectFlags aspect() const noexcept { return m_info.aspect; }
    std::uint32_t width()  const noexcept { return m_info.width;  }
    std::uint32_t height() const noexcept { return m_info.height; }
    std::uint32_t depth()  const noexcept { return m_info.depth;  }
    std::uint32_t baseArrayLayer() const noexcept { return m_baseArrayLayer; }
    std::uint32_t arrayLayers() const noexcept { return m_arrayLayers; }
    bool isArrayLayerView() const noexcept { return m_arrayOwner != nullptr; }
    std::uint32_t mipLevels() const noexcept { return m_mipLevels; }
    VkDeviceSize allocationSize() const noexcept { return m_allocationSize; }
    bool exportable() const noexcept { return m_info.exportFd; }
    // Allocation facts only: neither query proves layout, readiness or lifetime.
    [[nodiscard]] bool belongsTo(const Context& context) const noexcept { return m_ctx == &context; }
    [[nodiscard]] bool hasSampledUsage() const noexcept {
        return (m_info.usage & VK_IMAGE_USAGE_SAMPLED_BIT) != 0U;
    }
    VkSampleCountFlagBits samples() const noexcept { return m_info.samples; }
    bool subsampledAttachment() const noexcept { return m_info.subsampledAttachment; }
    // Effective native usage, including transfer-source permission for mips.
    VkImageUsageFlags usage() const noexcept { return m_info.usage; }
    VkMemoryPropertyFlags memoryProperties() const noexcept { return m_memoryProperties; }

    // Returns a new opaque-memory FD, or -1 when this image was not created
    // exportable / the Vulkan entry point is unavailable. The caller owns the
    // returned descriptor and must close it unless the importing API consumes it.
    [[nodiscard]] int exportFd() const;

    // Upload one base-level byte span to a single-sample sampled 2D image with
    // transfer-destination usage and one color/depth/stencil aspect. Empty input
    // is a no-op; non-empty input requires source data. When generateMips=true
    // this helper builds remaining color mips only with admitted linear blits.
    // Non-empty byte count must equal the tightly packed base-level footprint,
    // including rounded whole blocks for BC7/ASTC6x6. Admitted formats are the
    // backend's R/RG/RGBA float and UNORM/sRGB texture subset plus D16, D32 and
    // S8 single aspects; unlisted/planar/combined depth-stencil formats reject.
    // Source storage must actually contain the declared bytes; pointer lifetime
    // and readability remain caller duties. No row pitch or trailing bytes.
    // It deliberately rejects an explicit, non-generated
    // multi-mip image because one byte span cannot describe all mip regions;
    // those use AsyncUploader::uploadImageRegions instead.
    // Image is left in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL on success.
    void uploadStaged(const void* srcData, VkDeviceSize bytes);

    // Struct describing one slice (level) in a precomputed mip chain upload.
    struct MipUploadSlice {
        std::uint32_t level = 0;
        std::uint32_t width = 1;
        std::uint32_t height = 1;
        VkDeviceSize byteOffset = 0;
        VkDeviceSize byteSize = 0;
    };

    // Cold synchronous upload of every mip from one contiguous byte buffer.
    // Requires a 2D single-sample sampled transfer destination and exactly one
    // tightly packed slice per level, in increasing level order. Slice offsets
    // align to both 4 bytes and the format's texel block size (up to 16 bytes).
    // All metadata is validated before staging allocation/command recording.
    // Caller owns source bounds/readability and exclusive destination access;
    // contents are discarded (UNDEFINED), then left SHADER_READ_ONLY_OPTIMAL
    // for fragment sampling. The graphics queue is submitted and waited once.
    void uploadMipChainStaged(const void* data, VkDeviceSize totalBytes, std::span<const MipUploadSlice> mips);

    // One-time transition of the whole image (every mip) from UNDEFINED to
    // `layout`, submitted and waited immediately. For images that are
    // *consumed before they are first written* — e.g. a temporal resource
    // like the Hi-Z pyramid, whose frame-N consumer reads frame N-1's
    // output: on frame 0 there is no previous output, and sampling an
    // UNDEFINED-layout image is illegal (VUID-09600) even if the values
    // read are never trusted. Contents after priming are undefined garbage;
    // only the *layout* becomes valid — callers must still make frame-0
    // results harmless (the culling history seed does exactly that).
    void primeLayout(VkImageLayout layout);

    // Convenience for descriptor binding.
    VkDescriptorImageInfo descriptorInfo() const noexcept {
        VkDescriptorImageInfo i{};
        i.sampler     = m_sampler;
        i.imageView   = m_view;
        i.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return i;
    }

private:
    Image() = default;
    void destroy() noexcept;

    Context*        m_ctx       = nullptr;
    std::shared_ptr<Image> m_arrayOwner;
    CreateInfo      m_info{};
    VkImage         m_image     = VK_NULL_HANDLE;
    VkDeviceMemory  m_memory    = VK_NULL_HANDLE;
    VkImageView     m_view      = VK_NULL_HANDLE;
    VkSampler       m_sampler   = VK_NULL_HANDLE;
    std::optional<SamplerState> m_samplerState;
    VkDeviceSize    m_allocationSize = 0U;
    VkMemoryPropertyFlags m_memoryProperties = 0;
    std::uint32_t   m_baseArrayLayer = 0;
    std::uint32_t   m_arrayLayers = 1;
    // Actual mip count: explicitMipLevels wins; otherwise one level unless
    // generateMips requests the canonical full chain.
    std::uint32_t   m_mipLevels = 1;
};

}  // namespace mgfx::vk
