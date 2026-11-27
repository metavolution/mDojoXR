// Production IBL methods are extracted verbatim; Vulkan and bake sinks are controlled.
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

using VkDeviceSize = std::uint64_t;
using VkCommandBuffer = int;
constexpr int VK_IMAGE_LAYOUT_UNDEFINED = 0, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL = 1;
constexpr int VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL = 2, VK_IMAGE_ASPECT_COLOR_BIT = 1;
constexpr int VK_PIPELINE_STAGE_2_HOST_BIT = 1, VK_PIPELINE_STAGE_2_COPY_BIT = 2;
constexpr int VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT = 4;
constexpr int VK_ACCESS_2_HOST_WRITE_BIT = 1, VK_ACCESS_2_TRANSFER_READ_BIT = 2;
constexpr int VK_ACCESS_2_TRANSFER_WRITE_BIT = 4, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT = 8;
namespace {
unsigned checks = 0;
void check(bool value, const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
}
namespace mgfx {
namespace pbr {
struct Atmosphere { int id = 0; };
using IBLAtmosphereFingerprint = int;
int fingerprint(const Atmosphere& a) noexcept { return a.id; }
struct IBLBakeTile {};
struct Scheduler {
    bool ready = false;
    Atmosphere atmosphere{};
    bool swapReady() const { return ready; }
    const Atmosphere& planAtmosphere() const { return atmosphere; }
};
struct IBLBakeDriver {
    Scheduler sched;
    unsigned ticks = 0, consumed = 0;
    Scheduler& scheduler() { return sched; }
    const Scheduler& scheduler() const { return sched; }
    struct Status { std::size_t tilesReleased; };
    Status tick(const Atmosphere& atmosphere, IBLBakeTile*, std::size_t) {
        ++ticks; sched.atmosphere = atmosphere; return {1};
    }
    void commit(const IBLBakeTile&) { sched.ready = true; }
    void consumeSwap() noexcept { ++consumed; sched.ready = false; }
};
}
namespace vk {
using ResourceID = int;
constexpr ResourceID kInvalidResourceID = -1;
struct ResourceState { int layout, stage, access, aspect; };
struct Buffer {
    int handle() const { return 5; }
    VkDeviceSize size() const { return 8; }
};
struct RenderGraph {
    bool fail = false;
    int builds = 0, next = 0;
    std::function<void(VkCommandBuffer)> callback;
    ResourceID registerImage(const char*, int, int, ResourceState) { return next++; }
    ResourceID registerBuffer(const char*, int, ResourceState, int, VkDeviceSize) { return next++; }
    struct Builder {
        RenderGraph& graph;
        std::function<void(VkCommandBuffer)> callback;
        Builder& readBuffer(ResourceID, int, int) { return *this; }
        Builder& write(ResourceID, int, int, int) { return *this; }
        Builder& publishImage(ResourceID, int, int, int) { return *this; }
        template<class F> Builder& execute(F&& f) { callback = std::forward<F>(f); return *this; }
        void build() {
            if (graph.fail) throw std::runtime_error("graph capacity");
            ++graph.builds; graph.callback = std::move(callback);
        }
    };
    Builder addPass(const char*) { return {*this, {}}; }
    void record() { check(bool(callback), "missing callback"); auto f = std::move(callback); f(0); }
};
}
struct IBLPass {
    struct GraphResources { vk::ResourceID irradiance = vk::kInvalidResourceID, radiance = vk::kInvalidResourceID; };
    struct Config { bool enabled = true; } m_cfg;
    struct Cube { int image = 1; } m_envIrradianceCube, m_envRadianceCube;
    std::optional<pbr::IBLAtmosphereFingerprint> m_acceptedBakeKey = 1;
    std::optional<pbr::Atmosphere> m_candidateAtmosphere;
    std::optional<pbr::IBLBakeDriver> m_iblDriver = pbr::IBLBakeDriver{};
    std::unique_ptr<vk::Buffer> m_iblStagingBuf = std::make_unique<vk::Buffer>();
    std::vector<pbr::IBLBakeTile> m_iblTileScratch{1};
    pbr::Atmosphere m_lastBakedAtmosphere{};
    VkDeviceSize m_iblBakeCursor = 0;
    std::uint64_t m_stagingSubmissionSerial = 0;
    bool m_uploadPending = false, m_uploadRecorded = false, m_uploadUncertain = false, m_envCubesBaked = true;
    unsigned copies = 0;
    bool envCubesBaked() const { return m_envCubesBaked || m_acceptedBakeKey.has_value(); }
    void bakeTile(const pbr::IBLBakeTile&, const pbr::Atmosphere&, VkDeviceSize& cursor) { cursor += 8; }
    void uploadBakedCubes(VkCommandBuffer, bool) { ++copies; }
    void prepareFrame(const pbr::Atmosphere&, std::uint64_t);
    bool uploadReady() const noexcept;
    GraphResources registerResources(vk::RenderGraph&) const;
    void registerUploadPass(vk::RenderGraph&, GraphResources);
    void recordPreparedUpload(VkCommandBuffer);
    void settleUpload(std::uint64_t, bool) noexcept;
#include "ibl_release.inc"
};
#include "ibl_methods.inc"
}
namespace {
using namespace mgfx;
void registerReady(IBLPass& pass, vk::RenderGraph& graph) {
    const auto resources = pass.registerResources(graph);
    pass.registerUploadPass(graph, resources);
}
void lifecycle() {
    IBLPass pass;
    vk::RenderGraph graph;
    pass.prepareFrame({2}, 0);
    check(pass.uploadReady() && pass.m_candidateAtmosphere->id == 2, "candidate not ready");
    graph.fail = true;
    bool buildFailed = false;
    try { registerReady(pass, graph); } catch (const std::runtime_error&) { buildFailed = true; }
    check(buildFailed && pass.uploadReady() && !pass.m_uploadPending, "build failure lost candidate");
    graph.fail = false;
    registerReady(pass, graph); pass.settleUpload(0, true);
    check(pass.uploadReady() && !pass.m_uploadUncertain, "unrecorded unknown retained staging");
    registerReady(pass, graph); pass.settleUpload(11, true);
    check(pass.uploadReady() && *pass.m_acceptedBakeKey == 1 && pass.m_iblDriver->consumed == 0,
          "unrecorded accepted work published");
    registerReady(pass, graph); graph.record();
    check(pass.copies == 1 && *pass.m_acceptedBakeKey == 1 && pass.m_iblDriver->consumed == 0,
          "recording published candidate");
    pass.settleUpload(0, false);
    check(pass.uploadReady() && *pass.m_acceptedBakeKey == 1, "rejection lost candidate");
    registerReady(pass, graph); graph.record(); pass.settleUpload(12, true);
    check(*pass.m_acceptedBakeKey == 2 && pass.m_iblDriver->consumed == 1 &&
          pass.m_stagingSubmissionSerial == 12 && !pass.m_candidateAtmosphere, "acceptance failed");
    pass.prepareFrame({3}, 11);
    check(!pass.m_candidateAtmosphere && pass.m_iblDriver->ticks == 1, "in-flight staging reused");
    pass.prepareFrame({3}, 12);
    check(pass.uploadReady() && pass.m_candidateAtmosphere->id == 3 && pass.m_iblDriver->ticks == 2,
          "completion did not allow next candidate");
}
void uncertain() {
    IBLPass pass;
    vk::RenderGraph graph;
    pass.prepareFrame({2}, 0); registerReady(pass, graph); graph.record(); pass.settleUpload(0, true);
    check(pass.m_uploadUncertain && pass.m_uploadPending && pass.m_uploadRecorded &&
          pass.m_candidateAtmosphere && *pass.m_acceptedBakeKey == 1, "unknown was not retained");
    pass.releaseBakeIntermediates();
    check(bool(pass.m_iblStagingBuf) && bool(pass.m_iblDriver), "unknown released staging");
    bool refused = false;
    try { pass.prepareFrame({3}, UINT64_MAX); } catch (const std::logic_error&) { refused = true; }
    check(refused && !pass.uploadReady(), "unknown allowed reuse");
    pass.settleUpload(42, true);
    check(pass.m_uploadUncertain && *pass.m_acceptedBakeKey == 1, "unknown later committed");
}
void disabled() {
    IBLPass pass;
    pass.m_cfg.enabled = false;
    vk::RenderGraph graph;
    pass.prepareFrame({2}, 0); registerReady(pass, graph);
    check(!pass.m_candidateAtmosphere && graph.builds == 0 && pass.m_iblDriver->ticks == 0,
          "disabled IBL did work");
}
}
int main() {
    try { lifecycle(); uncertain(); disabled(); std::printf("IBL upload lifecycle: %u checks passed\n", checks); }
    catch (const std::exception& e) { std::fprintf(stderr, "FAIL: %s\n", e.what()); return 1; }
}
