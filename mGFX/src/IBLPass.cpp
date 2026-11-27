// Engine_IBL.cpp — real prefiltered cubemap IBL (Phase 3.7+).
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// The earlier mGFX ambient term sampled the *analytical* sky (host
// `sampleAtmosphere` mirrored as shader `sampleAnalyticalSky`) once for
// the surface normal and once for the reflection vector. That gives the
// shader something better than vec3(0) when no real cubemap is bound, but
// it is two-sample radiance, not integrated irradiance — diffuse looks
// flat and specular is a hard mirror with no roughness response.
//
// Real IBL fixes both at the cost of two prefiltered cubes:
//
//   * irradiance cube  (32×32×6, single mip)
//       For each output direction N, the integrated diffuse irradiance:
//           E(N) = ∫_Ω L(ω) · max(0, N·ω) dω
//       Estimated with cosine-weighted importance sampling — the Monte-
//       Carlo PDF `cos(θ)/π` cancels the cosine factor, so the estimator
//       collapses to `(π/N_samples) · Σ L(ω_i)`. We store *without* the
//       leading π so the shader can multiply by albedo · (1-metallic) and
//       call it ambient diffuse (consistent with the earlier shader).
//
//   * radiance cube    (128×128×6, 6 mips)
//       For each (output direction N, roughness α), the GGX-prefiltered
//       specular incoming radiance:
//           Lr(N, α) ≈ (Σ L(L_i) · NoL_i) / (Σ NoL_i)
//       with H importance-sampled from D_GGX, L = reflect(-N, H), and
//       Karis's V=N approximation. Mip i corresponds to roughness =
//           i / (mipLevels - 1)         ∈ [0, 1]
//       so mip 0 is a perfect mirror (sharp reflection) and the smallest
//       mip is full diffuse. mesh.frag picks its mip with
//           textureLod(cube, R, roughness * (mipLevels - 1)).
//
// Both cubes consume the same `Atmosphere` struct that the analytical-sky
// path uses, so flipping `quality.envIBLEnabled` is a pure quality lift
// without changing the visual identity of the scene.
//
// ─── COST ──────────────────────────────────────────────────────────────────
// Bake runs on the CPU during init (and on `setAtmosphere` if envIBL is
// active). Sample budget per output texel:
//   irradiance:  64 cosine-weighted Hammersley samples
//   radiance:    32 GGX-importance Hammersley samples per mip
// Total work is ≈ 32×32×6 · 64  +  Σ_i (size_i² · 6 · 32) ≈ 1.5M sky
// evaluations; each evaluation is a smoothstep blend of three tinted
// vec3s plus a worldRadiance multiply. Wall-clock: a couple of ms on a
// modern CPU. Idempotent — `bakeEnvCubes` short-circuits when the supplied
// atmosphere matches `m_lastBakedAtmosphere` byte-for-byte.
//
// ─── DESCRIPTOR LAYOUT ─────────────────────────────────────────────────────
// View set 0 grows two new combined-image-sampler bindings (one per cube):
//
//      binding 5 = samplerCube envIrradianceMap
//      binding 6 = samplerCube envRadianceMap
//
// When `quality.envIBLEnabled = false` the engine binds the 1×1 black
// stub cube into both slots — the shader's `envIBLActive` gate (packed
// into AtmosphereBlock.atmosControl.z by `packAtmosphere`) then routes
// ambient through the analytical-sky fallback so disabling the toggle is
// bit-identical to the pre-Phase-3.7+ path.
//
// ─── REFERENCES ────────────────────────────────────────────────────────────
//   "Real Shading in Unreal Engine 4", Brian Karis 2013          — split-sum
//                                                                   prefilter
//   "Image-Based Lighting with the GGX Microfacet Model", Krivanek 2014
//   Filament documentation §4.6 (Prefiltered importance-sampling)
//   learnopengl.com/PBR/IBL/Specular-IBL                          — practical
//                                                                   recipe

#include "vk/ImageCopyFootprint.h"

#include "IBLPass.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/IBLBakeDriver.h"
#include "mgfx/pbr/IBLBakeScheduler.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/vk/Common.h"
#include "vk/RenderGraph.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mgfx {

namespace {

template <typename Fn>
void oneShotSubmit(vk::Context& ctx, Fn&& fn) {
    auto& dev = ctx.device();
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    try {
        VkCommandPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pci.queueFamilyIndex = dev.queueFamilies().graphics;
        VK_CHECK(vkCreateCommandPool(dev.logical(), &pci, nullptr, &pool));

        VkCommandBufferAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool = pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(dev.logical(), &ai, &cmd));

        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK_CHECK(vkBeginCommandBuffer(cmd, &bi));

        std::forward<Fn>(fn)(cmd);

        VK_CHECK(vkEndCommandBuffer(cmd));
    } catch (...) {
        if (pool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(dev.logical(), pool, nullptr);
        }
        throw;
    }

    VkCommandBufferSubmitInfo csi{};
    csi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    csi.commandBuffer = cmd;
    VkSubmitInfo2 si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    si.commandBufferInfoCount = 1;
    si.pCommandBufferInfos = &csi;
    {
        const auto queueAccess = dev.lockGraphicsQueue();
        VK_CHECK(vkQueueSubmit2(dev.graphicsQueue(), 1, &si, VK_NULL_HANDLE));
        VK_CHECK(vkQueueWaitIdle(dev.graphicsQueue()));
    }
    vkDestroyCommandPool(dev.logical(), pool, nullptr);
}

// ─── Half-float pack ──────────────────────────────────────────────────────
// IEEE 754 binary16. Branchless variant; finite/normal range covers everything
// the bake produces (radiance ≤ ~10 from a worldRadiance≤8 atmosphere fits in
// half-float without saturation).
std::uint16_t packHalf(float f) {
    std::uint32_t bits;
    std::memcpy(&bits, &f, sizeof(bits));
    std::uint32_t sign = (bits >> 31) & 0x1u;
    std::int32_t  exp  = static_cast<std::int32_t>((bits >> 23) & 0xFFu) - 127 + 15;
    std::uint32_t mant = bits & 0x7FFFFFu;
    if (exp >= 31) {
        // Inf or NaN, or overflow. Clamp to half-max with sign preserved.
        return static_cast<std::uint16_t>((sign << 15) | (30u << 10) | 0x3FFu);
    } else if (exp <= 0) {
        // Subnormal or underflow → zero.
        return static_cast<std::uint16_t>(sign << 15);
    }
    return static_cast<std::uint16_t>(
        (sign << 15) | (static_cast<std::uint32_t>(exp) << 10) | (mant >> 13));
}

void packRGBA16F(const math::vec4& v, std::uint16_t out[4]) {
    out[0] = packHalf(v.x);
    out[1] = packHalf(v.y);
    out[2] = packHalf(v.z);
    out[3] = packHalf(v.w);
}

// ─── Hammersley low-discrepancy sequence (Karis split-sum recipe) ─────────
math::vec2 hammersley(std::uint32_t i, std::uint32_t N) {
    std::uint32_t bits = i;
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u)  | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u)  | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u)  | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u)  | ((bits & 0xFF00FF00u) >> 8u);
    return math::vec2(static_cast<float>(i) / static_cast<float>(N),
                       static_cast<float>(bits) * 2.3283064365386963e-10f);
}

// ─── Cube face → world-direction mapping ───────────────────────────────────
// Vulkan inherits OpenGL/D3D cube-face convention. For face index f and
// pixel coordinate (px, py) in [0, size), the per-texel sampled direction is:
//   u = 2 (px + 0.5) / size - 1
//   v = 2 (py + 0.5) / size - 1
//   face 0 (+X):  ( +1, -v, -u )
//   face 1 (-X):  ( -1, -v,  u )
//   face 2 (+Y):  (  u, +1,  v )      // Y-up
//   face 3 (-Y):  (  u, -1, -v )
//   face 4 (+Z):  (  u, -v, +1 )
//   face 5 (-Z):  ( -u, -v, -1 )
math::vec3 cubeFaceDirection(std::uint32_t face, std::uint32_t px, std::uint32_t py,
                              std::uint32_t size) {
    const float fSize = static_cast<float>(size);
    const float u = 2.0f * (static_cast<float>(px) + 0.5f) / fSize - 1.0f;
    const float v = 2.0f * (static_cast<float>(py) + 0.5f) / fSize - 1.0f;
    math::vec3 d;
    switch (face) {
        case 0: d = math::vec3( 1.0f, -v, -u); break;
        case 1: d = math::vec3(-1.0f, -v,  u); break;
        case 2: d = math::vec3( u,  1.0f,  v); break;
        case 3: d = math::vec3( u, -1.0f, -v); break;
        case 4: d = math::vec3( u, -v,  1.0f); break;
        default:d = math::vec3(-u, -v, -1.0f); break;  // face 5
    }
    return glm::normalize(d);
}

// Build a tangent-space basis (T, B, N) for a unit normal — used to rotate
// hemisphere samples from local-Z-up into world space.
void tangentFrame(const math::vec3& N, math::vec3& T, math::vec3& B) {
    const math::vec3 up = std::fabs(N.y) < 0.999f
                            ? math::vec3(0.0f, 1.0f, 0.0f)
                            : math::vec3(1.0f, 0.0f, 0.0f);
    T = glm::normalize(glm::cross(up, N));
    B = glm::cross(N, T);
}

// ─── Precomputed Hammersley tables for canonical IBL sample counts ─────────
constexpr std::uint32_t kDefaultIrradianceSamples = 64u;
constexpr std::uint32_t kDefaultRadianceSamples   = 32u;

struct IrradianceSampleTable {
    std::array<math::vec3, kDefaultIrradianceSamples> localDirs{};
    float invSampleCount = 1.0f / static_cast<float>(kDefaultIrradianceSamples);
};

struct RadianceAzimuthEntry {
    float cosPhi = 1.0f;
    float sinPhi = 0.0f;
    float xiY    = 0.0f;
};

using RadianceAzimuthTable = std::array<RadianceAzimuthEntry, kDefaultRadianceSamples>;

const IrradianceSampleTable& defaultIrradianceSampleTable() {
    static const IrradianceSampleTable kTable = [] {
        IrradianceSampleTable table{};
        for (std::uint32_t i = 0; i < kDefaultIrradianceSamples; ++i) {
            const math::vec2 xi    = hammersley(i, kDefaultIrradianceSamples);
            const float      phi   = math::kTwoPi * xi.x;
            const float      cosTh = std::sqrt(1.0f - xi.y);  // cosine-weighted
            const float      sinTh = std::sqrt(xi.y);
            table.localDirs[i] = math::vec3(
                sinTh * std::cos(phi),
                sinTh * std::sin(phi),
                cosTh);
        }
        return table;
    }();
    return kTable;
}

const RadianceAzimuthTable& defaultRadianceAzimuthTable() {
    static const RadianceAzimuthTable kTable = [] {
        RadianceAzimuthTable table{};
        for (std::uint32_t i = 0; i < kDefaultRadianceSamples; ++i) {
            const math::vec2 xi  = hammersley(i, kDefaultRadianceSamples);
            const float      phi = math::kTwoPi * xi.x;
            table[i] = RadianceAzimuthEntry{
                .cosPhi = std::cos(phi),
                .sinPhi = std::sin(phi),
                .xiY    = xi.y,
            };
        }
        return table;
    }();
    return kTable;
}

// ─── Bake helpers ──────────────────────────────────────────────────────────
math::vec3 bakeIrradianceForDirection(const pbr::Atmosphere& a, const math::vec3& N,
                                      std::uint32_t numSamples) {
    if (numSamples == 0u) return math::vec3(0.0f);
    math::vec3 T, B;
    tangentFrame(N, T, B);
    math::vec3 sum(0.0f);
    if (numSamples == kDefaultIrradianceSamples) {
        const auto& table = defaultIrradianceSampleTable();
        for (std::uint32_t i = 0; i < kDefaultIrradianceSamples; ++i) {
            const math::vec3& Llocal = table.localDirs[i];
            const math::vec3  L      = T * Llocal.x + B * Llocal.y + N * Llocal.z;
            sum += pbr::sampleAtmosphere(a, L);
        }
        return sum * table.invSampleCount;
    }
    for (std::uint32_t i = 0; i < numSamples; ++i) {
        const math::vec2 xi      = hammersley(i, numSamples);
        const float       phi     = math::kTwoPi * xi.x;
        const float       cosTh   = std::sqrt(1.0f - xi.y);     // cosine-weighted
        const float       sinTh   = std::sqrt(xi.y);
        const math::vec3  Llocal  = math::vec3(sinTh * std::cos(phi),
                                                sinTh * std::sin(phi),
                                                cosTh);
        const math::vec3  L       = T * Llocal.x + B * Llocal.y + N * Llocal.z;
        sum += pbr::sampleAtmosphere(a, L);
    }
    // Cosine-weighted importance sampling cancels the dω·cos factor; the
    // per-sample weight is 1, so the raw average is the correct estimator
    // for E(N) / π. The shader multiplies by albedo · (1-metallic) and
    // expects the cube to encode irradiance / π — so do *not* multiply by π.
    return sum * (1.0f / static_cast<float>(numSamples));
}

math::vec3 bakeRadianceForDirection(const pbr::Atmosphere& a, const math::vec3& N,
                                    float roughness, std::uint32_t numSamples) {
    // Mip 0 (roughness == 0) collapses to a delta — Monte-Carlo with importance
    // sampling underestimates because no sample lands exactly on the mirror
    // direction. Special-case to a single sky lookup along R = reflect(-V, N)
    // with V == N (Karis), which simplifies to L = N.
    if (roughness <= 1.0e-3f || numSamples == 0u) {
        return pbr::sampleAtmosphere(a, N);
    }
    const float alpha  = roughness * roughness;
    const float alpha2 = alpha * alpha;
    math::vec3 T, B;
    tangentFrame(N, T, B);
    math::vec3 sumL(0.0f);
    float       sumW = 0.0f;
    const math::vec3 V = N;   // Karis split-sum approximation
    if (numSamples == kDefaultRadianceSamples) {
        const auto& table = defaultRadianceAzimuthTable();
        for (std::uint32_t i = 0; i < kDefaultRadianceSamples; ++i) {
            const auto& entry = table[i];
            // GGX importance sampling — H from D_GGX(NoH) cosθ.
            const float cosTh = std::sqrt(
                (1.0f - entry.xiY) / (1.0f + (alpha2 - 1.0f) * entry.xiY));
            const float sinTh = std::sqrt(std::max(0.0f, 1.0f - cosTh * cosTh));
            const math::vec3 Hlocal = math::vec3(
                sinTh * entry.cosPhi,
                sinTh * entry.sinPhi,
                cosTh);
            const math::vec3 H = T * Hlocal.x + B * Hlocal.y + N * Hlocal.z;
            const math::vec3 L = glm::normalize(2.0f * glm::dot(V, H) * H - V);
            const float NoL = std::max(0.0f, glm::dot(N, L));
            if (NoL > 0.0f) {
                sumL += pbr::sampleAtmosphere(a, L) * NoL;
                sumW += NoL;
            }
        }
        return sumW > 0.0f ? sumL * (1.0f / sumW) : pbr::sampleAtmosphere(a, N);
    }
    for (std::uint32_t i = 0; i < numSamples; ++i) {
        const math::vec2 xi   = hammersley(i, numSamples);
        const float       phi  = math::kTwoPi * xi.x;
        // GGX importance sampling — H from D_GGX(NoH) cosθ.
        const float cosTh = std::sqrt((1.0f - xi.y) / (1.0f + (alpha2 - 1.0f) * xi.y));
        const float sinTh = std::sqrt(std::max(0.0f, 1.0f - cosTh * cosTh));
        const math::vec3 Hlocal = math::vec3(sinTh * std::cos(phi),
                                              sinTh * std::sin(phi),
                                              cosTh);
        const math::vec3 H = T * Hlocal.x + B * Hlocal.y + N * Hlocal.z;
        const math::vec3 L = glm::normalize(2.0f * glm::dot(V, H) * H - V);
        const float NoL = std::max(0.0f, glm::dot(N, L));
        if (NoL > 0.0f) {
            sumL += pbr::sampleAtmosphere(a, L) * NoL;
            sumW += NoL;
        }
    }
    return sumW > 0.0f ? sumL * (1.0f / sumW) : pbr::sampleAtmosphere(a, N);
}

// Emit a layout transition for the entire cube (all 6 layers, all mips).
void recordCubeTransitionAll(VkCommandBuffer cmd, VkImage img,
                              std::uint32_t mipLevels,
                              VkImageLayout oldL, VkImageLayout newL,
                              VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                              VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    VkImageMemoryBarrier2 b{};
    b.sType            = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask     = srcStage;
    b.srcAccessMask    = srcAccess;
    b.dstStageMask     = dstStage;
    b.dstAccessMask    = dstAccess;
    b.oldLayout        = oldL;
    b.newLayout        = newL;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image            = img;
    b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 6 };
    VkDependencyInfo di{};
    di.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers    = &b;
    vkCmdPipelineBarrier2(cmd, &di);
}

}  // namespace

// ─── allocCube helper (file-scope) ──────────────────────────────────────────
// Allocates a cube image with kCubeCompatible flag, 6 array layers, and
// `mipLevels` mips. Returns a CUBE-typed view spanning all faces and mips.
// Image usage is TRANSFER_DST + SAMPLED so the bake (vkCmdCopyBufferToImage)
// works and shaders can sample it.
static void allocCubeImage(vk::Context& ctx, VkFormat fmt,
                           std::uint32_t edge, std::uint32_t mipLevels,
                           VkImage& outImg, VkDeviceMemory& outMem,
                           VkImageView& outView) {
    auto& dev = ctx.device();
    VkImageCreateInfo ici{};
    ici.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.flags         = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    ici.imageType     = VK_IMAGE_TYPE_2D;
    ici.format        = fmt;
    ici.extent        = { edge, edge, 1 };
    ici.mipLevels     = mipLevels;
    ici.arrayLayers   = 6;
    ici.samples       = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling        = VK_IMAGE_TILING_OPTIMAL;
    ici.usage         = VK_IMAGE_USAGE_TRANSFER_DST_BIT
                      | VK_IMAGE_USAGE_SAMPLED_BIT;
    ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK_CHECK(vkCreateImage(dev.logical(), &ici, nullptr, &outImg));

    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements(dev.logical(), outImg, &mr);
    VkMemoryAllocateInfo mai{};
    mai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize  = mr.size;
    mai.memoryTypeIndex = vk::findMemoryType(dev.memoryProps(), mr.memoryTypeBits,
                                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK_CHECK(ctx.allocateMemory(&mai, nullptr, &outMem));
    VK_CHECK(vkBindImageMemory(dev.logical(), outImg, outMem, 0));

    VkImageViewCreateInfo ivi{};
    ivi.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivi.image    = outImg;
    ivi.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
    ivi.format   = fmt;
    ivi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, 6 };
    VK_CHECK(vkCreateImageView(dev.logical(), &ivi, nullptr, &outView));
}

void IBLPass::initialize() {
    auto& dev = m_ctx->device();

    // PreparedEnvironmentCubePayload has one deliberately narrow GPU ABI:
    // linear RGBA16F. Reject an incompatible host HDR format before creating
    // images; blindly copying half-float bytes into another format would make
    // the immutable source identity meaningless and can produce valid-looking
    // descriptors containing nonsensical texels.
    if (m_cfg.preparedEnvironment &&
        m_cfg.hdrFormat != VK_FORMAT_R16G16B16A16_SFLOAT) {
        throw std::invalid_argument(
            "prepared environment cube requires VK_FORMAT_R16G16B16A16_SFLOAT");
    }
    // The dynamic CPU bake and uploadBakedCubes use the same half-float ABI.
    // A correctly sized black stub must not hide an incompatible real payload.
    if (m_cfg.enabled && m_cfg.hdrFormat != VK_FORMAT_R16G16B16A16_SFLOAT) {
        throw std::invalid_argument(
            "dynamic environment cube requires VK_FORMAT_R16G16B16A16_SFLOAT");
    }
    const auto stubFaceBytes = vk::detail::uncompressedColorTexelBytes(m_cfg.hdrFormat);

    // Cube sampler — LINEAR + LINEAR mip filtering, edge-clamp on every
    // axis (cube edge seams are handled by VK_TRUE on the cube; clamp keeps
    // off-face filtering from picking up garbage).
    {
        VkSamplerCreateInfo sci{};
        sci.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter    = VK_FILTER_LINEAR;
        sci.minFilter    = VK_FILTER_LINEAR;
        sci.mipmapMode   = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.minLod       = 0.0f;
        const std::uint32_t configuredRadianceMips = m_cfg.preparedEnvironment
            ? m_cfg.preparedEnvironment->radianceMipLevels()
            : pbr::kEnvRadianceMips;
        sci.maxLod       = static_cast<float>(
            configuredRadianceMips > 0 ? configuredRadianceMips - 1u : 0u);
        sci.borderColor  = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
        VK_CHECK(vkCreateSampler(dev.logical(), &sci, nullptr, &m_envCubeSampler));
    }

    // Always allocate the 1×1×6 stub — bound at both bindings when envIBL
    // is off, so the descriptor set stays valid even at Basic tier.
    {
        // The bounded uncompressed format set uses at most 16 bytes per texel.
        const auto bytes = stubFaceBytes * 6u;
        const std::vector<std::uint8_t> zeros(bytes, 0u);
        m_envCubeStub.size      = 1;
        m_envCubeStub.mipLevels = 1;
        allocCubeImage(*m_ctx, m_cfg.hdrFormat, 1, 1,
                       m_envCubeStub.image, m_envCubeStub.memory, m_envCubeStub.view);

        // Upload six format-sized zero pixels and transition to SHADER_READ_ONLY.
        // One layered region avoids per-face buffer offsets that would violate
        // copy alignment when an admitted uncompressed texel is < 4 bytes.
        vk::Buffer staging(*m_ctx, bytes,
                            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                            vk::BufferLocation::HostVisible);
        staging.write(zeros.data(), bytes);

        oneShotSubmit(*m_ctx, [&](VkCommandBuffer cmd) {
            recordCubeTransitionAll(cmd, m_envCubeStub.image, 1,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

            VkBufferImageCopy region{};
            region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 6 };
            region.imageExtent = { 1, 1, 1 };
            vkCmdCopyBufferToImage(cmd, staging.handle(), m_envCubeStub.image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

            recordCubeTransitionAll(cmd, m_envCubeStub.image, 1,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        });
    }

    // Real environment ownership supports two sources with one GPU ABI:
    //   * dynamic atmosphere bake (legacy/default High diagnostic), or
    //   * immutable prepared cube payload supplied by the host.
    // Both publish the same irradiance/radiance descriptors. Only the former
    // owns an IBLBakeDriver and reacts to Atmosphere drift.
    if (m_cfg.enabled) {
        std::uint32_t irradianceEdge = pbr::kEnvIrradianceSize;
        std::uint32_t radianceEdge = pbr::kEnvRadianceSize;
        std::uint32_t radianceMips = pbr::kEnvRadianceMips;
        VkDeviceSize totalBytes = 0;

        if (m_cfg.preparedEnvironment) {
            const auto validation =
                pbr::validateEnvironmentCubePayload(*m_cfg.preparedEnvironment);
            if (!validation.ok) {
                throw std::invalid_argument(
                    "invalid prepared environment cube payload: " + validation.diagnostic);
            }
            irradianceEdge = m_cfg.preparedEnvironment->irradianceEdge();
            radianceEdge = m_cfg.preparedEnvironment->radianceEdge();
            radianceMips = m_cfg.preparedEnvironment->radianceMipLevels();
            totalBytes = static_cast<VkDeviceSize>(
                m_cfg.preparedEnvironment->bytes().size());
        } else {
            totalBytes = static_cast<VkDeviceSize>(pbr::environmentCubePayloadByteCount(
                irradianceEdge, radianceEdge, radianceMips));
        }

        m_iblStagingBuf = std::make_unique<vk::Buffer>(
            *m_ctx, totalBytes,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
            vk::BufferLocation::HostVisible);

        m_envIrradianceCube.size      = irradianceEdge;
        m_envIrradianceCube.mipLevels = 1;
        allocCubeImage(*m_ctx, m_cfg.hdrFormat, irradianceEdge, 1,
                       m_envIrradianceCube.image, m_envIrradianceCube.memory,
                       m_envIrradianceCube.view);

        m_envRadianceCube.size      = radianceEdge;
        m_envRadianceCube.mipLevels = radianceMips;
        allocCubeImage(*m_ctx, m_cfg.hdrFormat, radianceEdge, radianceMips,
                       m_envRadianceCube.image, m_envRadianceCube.memory,
                       m_envRadianceCube.view);

        // Initial transition to SHADER_READ_ONLY so descriptor writes are
        // valid even before the first bake.
        oneShotSubmit(*m_ctx, [&](VkCommandBuffer cmd) {
            recordCubeTransitionAll(cmd, m_envIrradianceCube.image,
                m_envIrradianceCube.mipLevels,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            recordCubeTransitionAll(cmd, m_envRadianceCube.image,
                m_envRadianceCube.mipLevels,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        });

        if (m_cfg.preparedEnvironment) {
            // Prepared-static source: bytes are already filtered into the
            // exact irradiance/radiance layout consumed by uploadBakedCubes.
            // Copy once and publish once; Atmosphere changes must never
            // trigger a rebake of immutable room/studio reflection data.
            const auto bytes = m_cfg.preparedEnvironment->bytes();
            std::memcpy(m_iblStagingBuf->mapped(), bytes.data(), bytes.size());
            oneShotSubmit(*m_ctx, [&](VkCommandBuffer cmd) {
                uploadBakedCubes(cmd);
            });
            m_envCubesBaked = true;
        } else {
            // Phase 3.8 — amortized atmosphere-bake driver. tilePixels =
            // max(irr,rad) so each tile covers exactly one full face,
            // preserving the canonical cursor layout uploadBakedCubes uses.
            constexpr std::uint32_t kIrradianceSamples = 64;
            constexpr std::uint32_t kRadianceSamples   = 32;
            pbr::IBLBakeDriverConfig driverCfg{};
            driverCfg.scheduler.tilePixels = static_cast<std::uint16_t>(
                std::max(pbr::kEnvIrradianceSize, pbr::kEnvRadianceSize));
            driverCfg.scheduler.irradianceSamples =
                static_cast<std::uint16_t>(kIrradianceSamples);
            driverCfg.scheduler.radianceSamples =
                static_cast<std::uint16_t>(kRadianceSamples);
            // coldBudget=64 > 42-tile plan → drains in one Cold tick (fast
            // first convergence after a new atmosphere). warmBudget=8 →
            // gentle refresh pace while a valid cube is already live.
            driverCfg.coldBudget           = 64;
            driverCfg.warmBudget           = 8;
            driverCfg.coldEscalationFrames = 16;
            m_iblDriver.emplace(driverCfg);

            const std::size_t scratchCap = static_cast<std::size_t>(
                std::max(driverCfg.coldBudget, driverCfg.warmBudget));
            m_iblTileScratch.resize(scratchCap);
        }
    }
}

IBLPass::IBLPass(vk::Context* ctx, const IBLPassConfig& cfg)
    : m_ctx(ctx), m_cfg(cfg)
{}

IBLPass::~IBLPass() {
    destroy();
}

void IBLPass::destroy() {
    if (!m_ctx) return;
    auto dev = m_ctx->device().logical();
    auto destroyCube = [&](EnvCube& c) {
        if (c.view)   { vkDestroyImageView(dev, c.view, nullptr);  c.view = VK_NULL_HANDLE; }
        if (c.image)  { vkDestroyImage(dev, c.image, nullptr);     c.image = VK_NULL_HANDLE; }
        if (c.memory) { m_ctx->freeMemory(c.memory);               c.memory = VK_NULL_HANDLE; }
    };
    destroyCube(m_envIrradianceCube);
    destroyCube(m_envRadianceCube);
    destroyCube(m_envCubeStub);
    if (m_envCubeSampler) {
        vkDestroySampler(dev, m_envCubeSampler, nullptr);
        m_envCubeSampler = VK_NULL_HANDLE;
    }
    // Phase 3.8: release driver + staging buffer (driver is optional, staging
    // is a unique_ptr — both tolerate being already-empty on double-destroy).
    m_iblDriver.reset();
    m_iblStagingBuf.reset();
}

void IBLPass::bakeTile(const pbr::IBLBakeTile& tile,
                       const pbr::Atmosphere& atmosphere, VkDeviceSize& cursor) {
    // Sequential packing matches full-face copy regions. A future smaller-tile
    // recipe must supply explicit destination offsets rather than append pixels.
    if (tile.x0 != 0 || tile.y0 != 0 ||
        tile.x1 != tile.edge || tile.y1 != tile.edge) {
        throw std::logic_error("IBL sequential packing requires full-face tiles");
    }
    const VkDeviceSize tileBytes =
        static_cast<VkDeviceSize>(tile.edge) * tile.edge * 8; // RGBA16F bytes.
    if (cursor > m_iblStagingBuf->size() ||
        tileBytes > m_iblStagingBuf->size() - cursor) {
        throw std::logic_error("IBL tile plan exceeds staging capacity");
    }
    auto* basePtr = static_cast<std::uint16_t*>(m_iblStagingBuf->mapped());
    for (std::uint32_t y = 0; y < tile.edge; ++y) {
        for (std::uint32_t x = 0; x < tile.edge; ++x) {
            const math::vec3 direction = cubeFaceDirection(tile.face, x, y, tile.edge);
            const math::vec3 radiance = (tile.cube == pbr::IBLBakeTile::Cube::Irradiance)
                ? bakeIrradianceForDirection(atmosphere, direction, tile.samples)
                : bakeRadianceForDirection(atmosphere, direction,
                                           tile.roughness, tile.samples);
            std::uint16_t pixel[4];
            packRGBA16F(math::vec4(radiance, 1.0f), pixel);
            std::memcpy(basePtr + cursor / 2, pixel, 8);
            cursor += 8;
        }
    }
}

// ─── uploadBakedCubes ─────────────────────────────────────────────────────
//
// Records the GPU-side blit of the pre-filled `m_iblStagingBuf` into the
// live irradiance + radiance cube images. Caller supplies the command
// buffer; this function only records barriers + copies — no submit, no wait.
//
// Layout contract: m_iblStagingBuf must contain a complete bake in canonical
// order — irradiance face 0..5 (single mip), then radiance face 0..5 for
// mip 0, face 0..5 for mip 1, ..., face 0..5 for mip kEnvRadianceMips-1.
// Both bakeEnvCubes (via oneShot) and prepareFrame guarantee this.
//
// Standalone boot upload enters sampled layout. The graph path already places
// both cubes in TRANSFER_DST_OPTIMAL and owns that initial transition.
// On exit they are back in SHADER_READ_ONLY_OPTIMAL, ready to be sampled.
void IBLPass::uploadBakedCubes(VkCommandBuffer cmd, bool transitionToTransfer) {
    const std::uint32_t irrEdge  = m_envIrradianceCube.size;
    const std::uint32_t radEdge0 = m_envRadianceCube.size;
    const std::uint32_t radMips  = m_envRadianceCube.mipLevels;

    auto faceBytes = [](std::uint32_t edge) -> VkDeviceSize {
        return static_cast<VkDeviceSize>(edge) * edge * 4 * 2;  // RGBA16F
    };

    if (transitionToTransfer) {
        recordCubeTransitionAll(cmd, m_envIrradianceCube.image,
            m_envIrradianceCube.mipLevels,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        recordCubeTransitionAll(cmd, m_envRadianceCube.image,
            m_envRadianceCube.mipLevels,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    }

    // Irradiance: 6 regions (face-major, single mip).
    VkDeviceSize bufCursor = 0;
    VkBufferImageCopy irrRegions[6]{};
    for (std::uint32_t f = 0; f < 6; ++f) {
        irrRegions[f].bufferOffset     = bufCursor;
        irrRegions[f].imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, f, 1 };
        irrRegions[f].imageExtent      = { irrEdge, irrEdge, 1 };
        bufCursor += faceBytes(irrEdge);
    }
    vkCmdCopyBufferToImage(cmd, m_iblStagingBuf->handle(),
        m_envIrradianceCube.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        6, irrRegions);

    // Radiance: one vkCmdCopyBufferToImage per mip (Vulkan requires uniform
    // imageExtent within a single call, so one call per mip level).
    for (std::uint32_t mip = 0; mip < radMips; ++mip) {
        const std::uint32_t edge = std::max(1u, radEdge0 >> mip);
        VkBufferImageCopy radRegions[6]{};
        for (std::uint32_t f = 0; f < 6; ++f) {
            radRegions[f].bufferOffset     = bufCursor;
            radRegions[f].imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, mip, f, 1 };
            radRegions[f].imageExtent      = { edge, edge, 1 };
            bufCursor += faceBytes(edge);
        }
        vkCmdCopyBufferToImage(cmd, m_iblStagingBuf->handle(),
            m_envRadianceCube.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            6, radRegions);
    }

    recordCubeTransitionAll(cmd, m_envIrradianceCube.image,
        m_envIrradianceCube.mipLevels,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    recordCubeTransitionAll(cmd, m_envRadianceCube.image,
        m_envRadianceCube.mipLevels,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

// ─── bakeEnvCubes ────────────────────────────────────────────────────────
//
// Boot-path synchronous bake. Called once from the Engine constructor
// (before the first runFrame) so the cubes are valid when the first frame
// records its draw commands. Uses IBLBakeDriver::oneShot to drain the
// entire plan in one call, then submits uploadBakedCubes via oneShotSubmit.
void IBLPass::bakeEnvCubes(const pbr::Atmosphere& atmos) {
    if (!m_cfg.enabled || m_cfg.preparedEnvironment) return;
    if (m_envIrradianceCube.image == VK_NULL_HANDLE ||
        m_envRadianceCube.image   == VK_NULL_HANDLE) {
        return;   // initEnvCubes was skipped — nothing to bake
    }

    const auto bakeKey = pbr::fingerprint(atmos);
    if (m_acceptedBakeKey && *m_acceptedBakeKey == bakeKey) return;
    // Cheap dirty-check: same atmosphere → no work.
    if (m_envCubesBaked &&
        std::memcmp(&atmos, &m_lastBakedAtmosphere, sizeof(pbr::Atmosphere)) == 0) {
        return;
    }
    if (m_candidateAtmosphere || m_stagingSubmissionSerial != 0 ||
        m_uploadPending || m_uploadUncertain) {
        throw std::logic_error("IBL synchronous bake requires idle staging ownership");
    }

    constexpr std::uint32_t kIrradianceSamples = 64;
    constexpr std::uint32_t kRadianceSamples   = 32;

    const std::uint32_t irrEdge  = m_envIrradianceCube.size;
    const std::uint32_t radEdge0 = m_envRadianceCube.size;

    // ── 1. CPU bake → m_iblStagingBuf (persistent; no local allocation) ──
    pbr::IBLBakeSchedulerConfig schedCfg{};
    schedCfg.tilePixels        = static_cast<std::uint16_t>(std::max(irrEdge, radEdge0));
    schedCfg.irradianceSamples = static_cast<std::uint16_t>(kIrradianceSamples);
    schedCfg.radianceSamples   = static_cast<std::uint16_t>(kRadianceSamples);

    VkDeviceSize cursor = 0;
    pbr::IBLBakeDriver::oneShot(atmos, schedCfg,
        [&](const pbr::IBLBakeTile& tile, const pbr::Atmosphere& planAtmosphere) {
            bakeTile(tile, planAtmosphere, cursor);
        });
    if (cursor != m_iblStagingBuf->size()) {
        throw std::logic_error("IBL boot candidate does not fill the cube copy layout");
    }

    // ── 2. GPU transfer: staging → cube images ────────────────────────────
    oneShotSubmit(*m_ctx, [&](VkCommandBuffer cmd) {
        uploadBakedCubes(cmd);
    });

    m_acceptedBakeKey     = bakeKey;
    m_lastBakedAtmosphere = atmos;
    m_envCubesBaked       = true;
    if (m_iblDriver) {
        m_iblDriver->noteUsableCube();
    }
}

void IBLPass::prepareFrame(const pbr::Atmosphere& atmosphere,
                           std::uint64_t completedSubmissionSerial) {
    if (!m_cfg.enabled || !m_iblDriver || !envCubesBaked()) return;
    if (m_uploadPending || m_uploadUncertain) {
        throw std::logic_error("IBL preparation requires previous frame settlement");
    }
    if (m_stagingSubmissionSerial != 0) {
        if (completedSubmissionSerial < m_stagingSubmissionSerial) return;
        m_stagingSubmissionSerial = 0;
    }
    // Completed candidates survive skipped/rejected recording unchanged.
    if (m_iblDriver->scheduler().swapReady()) return;
    if (!m_candidateAtmosphere) {
        if (m_acceptedBakeKey && *m_acceptedBakeKey == pbr::fingerprint(atmosphere)) return;
        m_candidateAtmosphere = atmosphere;
        m_iblBakeCursor = 0;
    }

    // Every face/mip integrates the SAME captured input. Live atmosphere changes
    // are naturally coalesced by reading the latest value after this bake retires.
    const auto status = m_iblDriver->tick(
        *m_candidateAtmosphere, m_iblTileScratch.data(), m_iblTileScratch.size());
    const pbr::Atmosphere& planAtm = m_iblDriver->scheduler().planAtmosphere();
    for (std::size_t i = 0; i < status.tilesReleased; ++i) {
        const auto& tile = m_iblTileScratch[i];
        bakeTile(tile, planAtm, m_iblBakeCursor);
        m_iblDriver->commit(tile);
    }

    if (m_iblDriver->scheduler().swapReady() &&
        m_iblBakeCursor != m_iblStagingBuf->size()) {
        throw std::logic_error("IBL candidate does not fill the cube copy layout");
    }
}

bool IBLPass::uploadReady() const noexcept {
    return m_candidateAtmosphere.has_value() && m_iblDriver &&
           m_iblDriver->scheduler().swapReady() &&
           m_stagingSubmissionSerial == 0 && !m_uploadPending && !m_uploadUncertain;
}

IBLPass::GraphResources IBLPass::registerResources(vk::RenderGraph& graph) const {
    if (!m_cfg.enabled || !envCubesBaked()) return {};
    const vk::ResourceState sampled{
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT};
    return {
        graph.registerImage("IBL.Irradiance", m_envIrradianceCube.image,
                            VK_IMAGE_ASPECT_COLOR_BIT, sampled),
        graph.registerImage("IBL.Radiance", m_envRadianceCube.image,
                            VK_IMAGE_ASPECT_COLOR_BIT, sampled),
    };
}

void IBLPass::registerUploadPass(vk::RenderGraph& graph, GraphResources resources) {
    if (!uploadReady()) return;
    if (resources.irradiance == vk::kInvalidResourceID ||
        resources.radiance == vk::kInvalidResourceID) {
        throw std::invalid_argument("IBL upload requires registered cube resources");
    }
    const auto staging = graph.registerBuffer(
        "IBL.Staging", m_iblStagingBuf->handle(),
        {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_HOST_BIT,
         VK_ACCESS_2_HOST_WRITE_BIT, 0}, 0, m_iblStagingBuf->size());
    graph.addPass("IBL_Upload")
        .readBuffer(staging, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT)
        .write(resources.irradiance, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
               VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT)
        .write(resources.radiance, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
               VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT)
        .publishImage(resources.irradiance, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)
        .publishImage(resources.radiance, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)
        .execute([this](VkCommandBuffer cmd) { recordPreparedUpload(cmd); })
        .build();
    // The caller has already installed the frame settlement callback. If graph
    // compilation or recording fails, rejection returns this candidate to ready.
    m_uploadPending = true;
    m_uploadRecorded = false;
}

void IBLPass::recordPreparedUpload(VkCommandBuffer cmd) {
    if (!m_uploadPending || m_uploadRecorded || m_uploadUncertain) {
        throw std::logic_error("IBL upload requires one pending graph attempt");
    }
    uploadBakedCubes(cmd, false); // Graph owns the initial transfer-destination state.
    m_uploadRecorded = true;
}

void IBLPass::settleUpload(std::uint64_t submittedSerial,
                           bool submissionAttempted) noexcept {
    if (!m_uploadPending || m_uploadUncertain) return;
    if (submittedSerial == 0 && submissionAttempted && m_uploadRecorded) {
        // The queue may still read both staging and cube images. The frame loop
        // stops after an uncertain submission; only checked teardown releases them.
        m_uploadUncertain = true;
        return;
    }
    m_uploadPending = false;
    const bool recorded = m_uploadRecorded;
    m_uploadRecorded = false;
    if (submittedSerial == 0 || !recorded) return;

    m_stagingSubmissionSerial = submittedSerial;
    m_acceptedBakeKey = pbr::fingerprint(*m_candidateAtmosphere);
    m_envCubesBaked = true;
    m_lastBakedAtmosphere = *m_candidateAtmosphere;
    if (m_iblDriver) m_iblDriver->consumeSwap();
    m_candidateAtmosphere.reset();
    m_iblBakeCursor = 0;
}

void IBLPass::validate(std::vector<std::string>& failures) const {
    if (m_envCubeStub.view == VK_NULL_HANDLE || m_envCubeSampler == VK_NULL_HANDLE) {
        failures.push_back("Env-IBL stub cube + sampler missing");
    }
    if (m_cfg.enabled) {
        if (m_envIrradianceCube.view == VK_NULL_HANDLE || m_envRadianceCube.view == VK_NULL_HANDLE) {
            failures.push_back("environment IBL enabled but real cube views missing");
        }
        if (!envCubesBaked()) {
            failures.push_back(m_cfg.preparedEnvironment
                ? "prepared environment IBL payload was not published"
                : "dynamic environment IBL cubes were never baked");
        }
    }
}

}  // namespace mgfx
