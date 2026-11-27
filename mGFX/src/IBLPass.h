#pragma once

#include "mgfx/IRenderPass.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Common.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/EnvironmentCubePayload.h"
#include "mgfx/pbr/IBLBakeDriver.h"
#include "mgfx/pbr/IBLBakeScheduler.h"

#include <memory>
#include <vector>
#include <optional>

namespace mgfx {

namespace vk { class RenderGraph; }

struct IBLPassConfig {
    bool enabled = true;
    VkFormat hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    std::shared_ptr<const pbr::EnvironmentCubePayload> preparedEnvironment;
};

class IBLPass : public IRenderPass {
public:
    IBLPass(vk::Context* ctx, const IBLPassConfig& cfg);
    ~IBLPass() override;

    void initialize();
    void destroy();

    // IRenderPass interface
    void prepare() override { initialize(); }
    void execute(const vk::FrameContext& /*fc*/) override {}
    void cleanup() override { destroy(); }
    void validate(std::vector<std::string>& failures) const override;

    void bakeEnvCubes(const pbr::Atmosphere& atmos);

    // Owner-thread preparation after FrameLoop observes completion. A candidate
    // freezes its input until accepted; newer intent is sampled on the next bake.
    void prepareFrame(const pbr::Atmosphere& atmosphere,
                      std::uint64_t completedSubmissionSerial);

    struct GraphResources {
        vk::ResourceID irradiance = vk::kInvalidResourceID;
        vk::ResourceID radiance = vk::kInvalidResourceID;
    };
    [[nodiscard]] GraphResources registerResources(vk::RenderGraph& graph) const;
    void registerUploadPass(vk::RenderGraph& graph, GraphResources resources);
    // A nonzero serial proves acceptance. Zero with no submission attempt
    // rejects and retains the candidate for retry; zero after an attempt means
    // the outcome is unknown and retains its resources until terminal teardown.
    void settleUpload(std::uint64_t submittedSerial, bool submissionAttempted) noexcept;

    bool envCubesBaked() const { return m_envCubesBaked || m_acceptedBakeKey.has_value(); }
    VkSampler sampler() const { return m_envCubeSampler; }
    VkImageView irradianceView() const { return m_envIrradianceCube.view; }
    VkImageView radianceView() const { return m_envRadianceCube.view; }
    VkImageView stubView() const { return m_envCubeStub.view; }
    std::uint32_t activeFaces() const { return m_activeFaces; }
    std::uint32_t radianceMipLevels() const {
        return m_envRadianceCube.mipLevels;
    }
    bool usesPreparedEnvironment() const {
        return static_cast<bool>(m_cfg.preparedEnvironment);
    }

    // Step-wise / lifecycle API
    [[nodiscard]] bool hasBakeIntermediates() const noexcept { return static_cast<bool>(m_iblStagingBuf); }
    [[nodiscard]] bool bakeInProgress() const noexcept {
        return m_candidateAtmosphere.has_value() ||
               (m_iblDriver && m_iblDriver->scheduler().stats().pendingTiles > 0);
    }
    void releaseBakeIntermediates() {
        if (m_candidateAtmosphere || m_stagingSubmissionSerial != 0 ||
            m_uploadPending || m_uploadUncertain) return;
        m_iblStagingBuf.reset();
        m_iblDriver.reset();
        m_iblBakeCursor = 0;
    }
    void bakeOneTargetStep() {}
    void captureStep() {}
    void recordSky(VkCommandBuffer /*cmd*/) {}
    void rebindDepthReference(VkImageView /*depthView*/) {}
    void invalidateCachedViewDescriptors() {}
    [[nodiscard]] VkImageView activeIrradianceCubeView() const noexcept { return irradianceView(); }
    [[nodiscard]] VkImageView activePrefilteredCubeView() const noexcept { return radianceView(); }
    [[nodiscard]] VkImageView activeBrdfLutView() const noexcept { return VK_NULL_HANDLE; }

private:
    [[nodiscard]] bool uploadReady() const noexcept;
    void bakeTile(const pbr::IBLBakeTile& tile, const pbr::Atmosphere& atmosphere,
                  VkDeviceSize& cursor);
    void recordPreparedUpload(VkCommandBuffer cmd);
    void uploadBakedCubes(VkCommandBuffer cmd, bool transitionToTransfer = true);

    struct EnvCube {
        VkImage        image     = VK_NULL_HANDLE;
        VkDeviceMemory memory    = VK_NULL_HANDLE;
        VkImageView    view      = VK_NULL_HANDLE;
        std::uint32_t  size      = 0;
        std::uint32_t  mipLevels = 1;
    };

    vk::Context* m_ctx = nullptr;
    IBLPassConfig m_cfg;

    EnvCube m_envIrradianceCube;
    EnvCube m_envRadianceCube;
    EnvCube m_envCubeStub;
    VkSampler m_envCubeSampler = VK_NULL_HANDLE;

    pbr::Atmosphere m_lastBakedAtmosphere{};
    bool m_envCubesBaked = false;

    std::optional<pbr::IBLAtmosphereFingerprint> m_acceptedBakeKey{};
    std::optional<pbr::Atmosphere> m_candidateAtmosphere{};
    // Host coherence does not make a CPU overwrite safe while a GPU copy reads.
    std::uint64_t m_stagingSubmissionSerial = 0;
    bool m_uploadPending = false;
    // Records only whether the pending graph callback actually emitted a copy.
    bool m_uploadRecorded = false;
    bool m_uploadUncertain = false;
    std::uint32_t m_activeFaces = 0;

    std::unique_ptr<vk::Buffer>       m_iblStagingBuf{};
    std::optional<pbr::IBLBakeDriver> m_iblDriver{};
    VkDeviceSize                      m_iblBakeCursor  = 0;
    std::vector<pbr::IBLBakeTile>     m_iblTileScratch{};
};

} // namespace mgfx
