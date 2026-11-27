#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <vulkan/vulkan.h>

#include "mgfx/RenderQuality.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/scene/TextureDecode.h"
#include "mgfx/scene/TexturePayload.h"
#include "TextureInputAdmission.h"

namespace mgfx::core { class TaskGraph; }
namespace mgfx::vk { class AsyncUploader; class Context; }

namespace mgfx::scene_adopt {

class AdoptionJobWindow;

inline constexpr VkPipelineStageFlags2 kTextureConsumerStage =
    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
inline constexpr VkAccessFlags2 kTextureConsumerAccess =
    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;

[[nodiscard]] VkSamplerAddressMode toVkWrap(scene::TextureSource::Wrap w) noexcept;
[[nodiscard]] VkFilter toVkFilter(scene::TextureSource::Filter f) noexcept;
[[nodiscard]] VkFormat toVkFormat(scene::TexturePayloadFormat format);

[[nodiscard]] std::string preparedTextureCacheKey(
    const scene::TextureSource& source,
    const scene::TexturePayload& payload);

[[nodiscard]] scene::TextureContentRecord textureContentRecord(
    const scene::TexturePayload& payload);

void completeTextureContentFacts(
    scene::TextureContentFacts& facts,
    const std::vector<std::shared_ptr<vk::Image>>& images);

class TextureCachePublicationGuard {
public:
    using Cache = std::unordered_map<std::string, std::weak_ptr<vk::Image>>;

    explicit TextureCachePublicationGuard(Cache& cache) noexcept : m_cache(&cache) {}
    ~TextureCachePublicationGuard() noexcept;

    void publish(const std::string& key, const std::shared_ptr<vk::Image>& image);
    void dismiss() noexcept { m_active = false; }

    TextureCachePublicationGuard(const TextureCachePublicationGuard&) = delete;
    TextureCachePublicationGuard& operator=(const TextureCachePublicationGuard&) = delete;

private:
    Cache* m_cache = nullptr;
    std::vector<std::string> m_insertedKeys;
    bool m_active = true;
};

struct TextureAdoptionState {
    std::shared_ptr<std::vector<std::uint8_t>> decodeFailures;
    std::shared_ptr<scene::TextureContentFacts> textureContent;
    std::shared_ptr<std::vector<scene::TextureNormalEncoding>> textureNormalEncodings;
    std::vector<std::string> textureCacheKeys;
    std::vector<std::int32_t> textureAliasOf;
    std::vector<std::uint8_t> textureUploaded;
};

struct TextureAdoptionLimits {
    std::size_t maxDecodedBytes;
    std::uint32_t maxDimension;
    bool adoptNormalMeanMips = false;
};

struct DomainArrayGroupPlan {
    bool doubleSided = false;
    std::vector<std::uint32_t> materialIndices;
    std::shared_ptr<vk::Image> albedoArrayOwner;
    std::shared_ptr<vk::Image> normalArrayOwner;
    std::shared_ptr<vk::Image> mraoArrayOwner;
};

struct DomainArrayCoalescingPlan {
    static constexpr std::uint32_t kNotCoalesced = ~std::uint32_t{0};

    std::vector<DomainArrayGroupPlan> groups;
    std::vector<std::uint32_t> materialToGroup;
    std::vector<std::uint16_t> materialToSlice;
    std::vector<std::shared_ptr<vk::Image>> preallocatedLayerViews;
    std::vector<std::int32_t> arrayTextureAliasOf;

    [[nodiscard]] bool active() const noexcept { return !groups.empty(); }
};

[[nodiscard]] DomainArrayCoalescingPlan buildDomainArrayCoalescingPlan(
    const scene::Scene& s,
    vk::Context& ctx,
    QualityTier qualityTier,
    const TextureAdoptionLimits& limits,
    bool allowDomainArrayCoalescing);

// Standalone preparation captures sources before enqueueing. Optional probes
// contain one entry per source slot (prepared entries unused); otherwise the
// captured input supplies its own probe. Facts-only probes do not retain bytes.
// The shared window owns job slots and concurrent decode/workspace reservations.
// Run on the adoption owner thread, never on a worker of its task pool.
[[nodiscard]] TextureAdoptionState prepareCandidateTextures(
    const scene::Scene& s,
    vk::Context& ctx,
    core::TaskGraph& taskGraph,
    vk::AsyncUploader& uploader,
    QualityTier qualityTier,
    const TextureAdoptionLimits& limits,
    TextureCachePublicationGuard::Cache& sceneTextureCache,
    scene::SceneHandle& handle,
    AdoptionJobWindow& uploadJobs,
    std::span<const scene::ImageProbe> admittedProbes = {});

// Consumes paired scene-admission inputs. Each queued decoder takes its own
// embedded lease; the caller no longer needs to keep these inputs alive.
[[nodiscard]] TextureAdoptionState prepareAdmittedCandidateTextures(
    const scene::Scene& s,
    vk::Context& ctx,
    core::TaskGraph& taskGraph,
    vk::AsyncUploader& uploader,
    QualityTier qualityTier,
    const TextureAdoptionLimits& limits,
    TextureCachePublicationGuard::Cache& sceneTextureCache,
    scene::SceneHandle& handle,
    AdoptionJobWindow& uploadJobs,
    std::vector<TextureInputAdmission> admittedInputs,
    const DomainArrayCoalescingPlan* domainArrayPlan = nullptr);

void finalizeAdoptedTextures(
    TextureAdoptionState& state,
    scene::SceneHandle& handle);

} // namespace mgfx::scene_adopt
