// Production graph compiler plus source-extracted exposure bodies and host command sinks.
#include "FrameGraphCapacity.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/pbr/AutoExposureUniformPacker.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

template<class T> T handle(std::uintptr_t n) { return reinterpret_cast<T>(n); }
struct Command { char op; std::uintptr_t a = 0, b = 0, c = 0; };
std::vector<Command> commands;
VkPipeline activePipeline = VK_NULL_HANDLE;
VkDescriptorSet activeSet = VK_NULL_HANDLE;
std::vector<mgfx::pbr::AutoExposurePushConstants> pushes;
extern "C" {
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo*) { commands.push_back({'B'}); }
VKAPI_ATTR void VKAPI_CALL vkCmdCopyBuffer(VkCommandBuffer, VkBuffer a, VkBuffer b, std::uint32_t n, const VkBufferCopy* r) {
    if (n != 1 || r->size != sizeof(float)) throw std::runtime_error("unexpected copy");
    commands.push_back({'C', reinterpret_cast<std::uintptr_t>(a), reinterpret_cast<std::uintptr_t>(b)});
}
VKAPI_ATTR void VKAPI_CALL vkCmdFillBuffer(VkCommandBuffer, VkBuffer b, VkDeviceSize, VkDeviceSize size, std::uint32_t value) {
    commands.push_back({'F', reinterpret_cast<std::uintptr_t>(b), size, value});
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline p) { activePipeline = p; }
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, std::uint32_t, std::uint32_t, const VkDescriptorSet* p, std::uint32_t, const std::uint32_t*) { activeSet = *p; }
VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, std::uint32_t, std::uint32_t size, const void* data) {
    if (size != sizeof(mgfx::pbr::AutoExposurePushConstants)) throw std::runtime_error("exposure push size");
    pushes.push_back(*static_cast<const mgfx::pbr::AutoExposurePushConstants*>(data));
}
VKAPI_ATTR void VKAPI_CALL vkCmdDispatch(VkCommandBuffer, std::uint32_t x, std::uint32_t y, std::uint32_t) {
    commands.push_back({'D', reinterpret_cast<std::uintptr_t>(activePipeline), reinterpret_cast<std::uintptr_t>(activeSet), (x << 16) | y});
}
}
namespace mgfx::vk {
struct RenderGraphDependencyTestAccess {
    using State = std::tuple<VkImageLayout, VkPipelineStageFlags2, VkAccessFlags2, VkImageAspectFlags>;
    using Resource = std::tuple<std::string, ResourceType, VkImage, VkBuffer, VkDeviceSize, VkDeviceSize, VkImageAspectFlags, State, State, std::uint64_t>;
    struct Snapshot {
        std::vector<Resource> resources;
        std::size_t passCount;
        std::uint32_t markers;
        std::array<std::size_t, RenderGraph::kMaxStageBoundaries> boundaries;
        bool operator==(const Snapshot&) const = default;
    };
    static State state(const ResourceState& s) { return {s.layout, s.stageMask, s.accessMask, s.aspectMask}; }
    static Snapshot snapshot(const RenderGraph& g) {
        Snapshot result{{}, g.m_passCount, g.m_stageBoundaryMask, g.m_stagePassBoundaries};
        for (const auto& r : g.m_resources)
            result.resources.emplace_back(r.name, r.type, r.image, r.buffer, r.bufferOffset, r.bufferSize, r.imageAspectMask, state(r.initialState), state(r.currentState), r.registrationEpoch);
        return result;
    }
    static const auto& buffers(const RenderGraph& graph, std::size_t pass) { return graph.m_barriersBeforePass.at(pass).bufferBarriers; }
    static std::size_t passes(const RenderGraph& graph) { return graph.m_passCount; }
    static const auto& pass(const RenderGraph& graph, std::size_t i) { return graph.m_passes.at(i); }
    static const auto& resources(const RenderGraph& graph) { return graph.m_resources; }
};
struct Buffer { VkBuffer value; VkBuffer handle() const { return value; } };
struct Pipeline { VkPipeline value; VkPipeline handle() const { return value; } VkPipelineLayout layout() const { return ::handle<VkPipelineLayout>(9); } };
struct FrameContext { std::uint32_t frameIndex = 0; double deltaSeconds = 0.016; };
}
namespace mgfx {
using PushConstants = pbr::AutoExposurePushConstants;
// The direct owner's barrier constants and helper come verbatim from production.
#include "exposure_barriers.inc"
#include "exposure_constants.inc"
struct FrameViewNames { std::string nameAutoExposure, nameHDRTarget, nameTarget; };
struct FrameViewContext { std::uint32_t resourceViewSlot = 0, viewCount = 2; const FrameViewNames* names = nullptr; };
struct HDR {
    struct Target { VkImage image; VkImageView view; };
    std::array<Target, 2> targets{{{::handle<VkImage>(80), ::handle<VkImageView>(71)},
                                   {::handle<VkImage>(81), ::handle<VkImageView>(72)}}};
    VkSampler hdrSampler() const { return ::handle<VkSampler>(73); }
    const Target& hdrTarget(std::uint32_t, std::uint32_t view) const { return targets.at(view); }
    VkExtent2D extent() const { return {32, 48}; }
};
struct AutoExposurePass {
    // This record-only fixture borrows handles; native ownership uses the real owner fixture.
    struct DescriptorSetHandle {
        VkDescriptorSet value;
        VkDescriptorSet get() const noexcept { return value; }
    };
    struct DescriptorBindingState { VkImageView view; VkSampler sampler; bool operator==(const DescriptorBindingState&) const = default; };
    bool m_prepared = true;
    std::uint32_t m_framesInFlight = 2;
    std::vector<std::unique_ptr<vk::Buffer>> m_exposureBuffers, m_histogramBuffers;
    std::unique_ptr<vk::Buffer> m_exposureHistory;
    std::unique_ptr<vk::Pipeline> m_histogramPipeline, m_averagePipeline;
    std::vector<std::uint8_t> m_exposureSlotNeutral{1, 1}, m_pendingNeutralFill{0, 0};
    std::vector<DescriptorSetHandle> m_descriptorSets;
    std::vector<DescriptorBindingState> m_boundDescriptors;
    bool prepared() const { return m_prepared; }
    std::size_t key(std::uint32_t frame, std::uint32_t view) const { return PresentationResourceKey{frame, view}.index(m_framesInFlight); }
    vk::Buffer* getExposureBuffer(std::uint32_t f) const { return f < m_exposureBuffers.size() ? m_exposureBuffers[f].get() : nullptr; }
    vk::Buffer* getHistogramBuffer(std::uint32_t f) const { return f < m_histogramBuffers.size() ? m_histogramBuffers[f].get() : nullptr; }
    vk::Buffer* getExposureHistoryBuffer() const { return m_exposureHistory.get(); }
    bool hasHdrDescriptor(std::uint32_t, std::uint32_t, VkImageView, VkSampler) const noexcept;
    void seedExposure(VkCommandBuffer, std::uint32_t);
    void publishExposure(VkCommandBuffer, std::uint32_t);
    void resetHistogram(VkCommandBuffer, std::uint32_t);
    void recordHistogram(VkCommandBuffer, std::uint32_t, std::uint32_t, VkExtent2D,
                         const pbr::AutoExposurePushConstants&);
    void recordAverage(VkCommandBuffer, std::uint32_t, const pbr::AutoExposurePushConstants&);
    void executeHistogram(VkCommandBuffer, std::uint32_t, std::uint32_t, VkExtent2D, float, float);
    void executeAverage(VkCommandBuffer, std::uint32_t, float, float, float, float = 2.0f,
                        std::optional<float> = std::nullopt, std::optional<float> = std::nullopt,
                        pbr::AutoExposureGainRange = {});
    void executeNeutral(VkCommandBuffer, std::uint32_t);
    void settleFrame(std::uint32_t, bool) noexcept;
    void execute(VkCommandBuffer, std::uint32_t, float, VkExtent2D, bool, float, float, float = 2.0f,
                 std::optional<float> = std::nullopt, std::optional<float> = std::nullopt,
                 pbr::AutoExposureGainRange = {});
    void recordCompute(VkCommandBuffer, std::uint32_t, float, VkExtent2D, bool = true,
                       float = -8.0f, float = 3.0f, float = 2.0f,
                       std::optional<float> = std::nullopt, std::optional<float> = std::nullopt,
                       pbr::AutoExposureGainRange = {});
};
struct PostProcessPipeline {
    struct Config { std::uint32_t framesInFlight = 2, viewCapacity = 2; } m_config;
    struct Settings {
        float autoExposureMinLogLum = -8, autoExposureMaxLogLum = 4;
        float autoExposureSpeed = 2.0f;
        std::optional<float> autoExposureBrightenSpeed, autoExposureDarkenSpeed;
        float autoExposureMinGain = 0.01f, autoExposureMaxGain = 64.0f;
        float autoExposureTargetLuminance = 0.18f;
    } m_runtimeSettings;
    bool m_initializationAttempted = true, m_initialized = true, enabled = true;
    AutoExposurePass* m_autoExposurePass = nullptr;
    std::unique_ptr<vk::Buffer> m_neutralExposureBuffer;
    HDR* m_hdrPass = nullptr;
    bool autoExposureEnabled() const { return enabled; }
    std::size_t validateViewKey(PresentationResourceKey) const;
    void validateViewFamily(std::uint32_t, std::span<const FrameViewContext>) const;
    void validateExposureFamily(const vk::FrameContext&, std::span<const FrameViewContext>) const;
    void validateExposureGraphInputs(const vk::RenderGraph&, const vk::FrameContext&, std::span<const FrameViewContext>) const;
    std::array<VkBuffer, 3> exposureGraphBuffers(std::uint32_t) const;
    void validateExposureGraphFamily(const vk::RenderGraph&, const vk::FrameContext&, std::span<const FrameViewContext>) const;
    void registerExposurePasses(vk::RenderGraph&, const vk::FrameContext&, std::span<const FrameViewContext>);
};
#include "exposure_bodies.inc"
}
using namespace mgfx;
using Access = vk::RenderGraphDependencyTestAccess;
void check(bool ok, const std::string& why) { if (!ok) throw std::runtime_error(why); }
bool samePush(const pbr::AutoExposurePushConstants& a, const pbr::AutoExposurePushConstants& b) {
    return a.minLogLum == b.minLogLum && a.inverseLogLumRange == b.inverseLogLumRange &&
           a.timeDelta == b.timeDelta && a.adaptationSpeed == b.adaptationSpeed &&
           a.darkeningSpeed == b.darkeningSpeed && a.minimumGain == b.minimumGain &&
           a.maximumGain == b.maximumGain && a.targetLuminance == b.targetLuminance;
}
constexpr auto transfer = VK_PIPELINE_STAGE_2_TRANSFER_BIT, compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, fragment = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr auto tr = VK_ACCESS_2_TRANSFER_READ_BIT, tw = VK_ACCESS_2_TRANSFER_WRITE_BIT, sr = VK_ACCESS_2_SHADER_READ_BIT, sw = VK_ACCESS_2_SHADER_WRITE_BIT;
struct Fixture {
    HDR hdr;
    AutoExposurePass owner;
    PostProcessPipeline pipeline;
    vk::FrameContext frame;
    std::array<FrameViewNames, 2> names{{{"eye0", "hdr0"}, {"eye1", "hdr1"}}};
    std::array<FrameViewContext, 2> views{{{0, 2, &names[0]}, {1, 2, &names[1]}}};
    Fixture() {
        names[0].nameTarget = "target0"; names[1].nameTarget = "target1";
        for (unsigned i = 0; i < 2; ++i) {
            owner.m_exposureBuffers.push_back(std::make_unique<vk::Buffer>(::handle<VkBuffer>(10 + i)));
            owner.m_histogramBuffers.push_back(std::make_unique<vk::Buffer>(::handle<VkBuffer>(20 + i)));
            for (unsigned eye = 0; eye < 2; ++eye) {
                owner.m_descriptorSets.push_back({::handle<VkDescriptorSet>(100 + i * 2 + eye)});
                owner.m_boundDescriptors.push_back({hdr.targets[eye].view, hdr.hdrSampler()});
            }
        }
        owner.m_exposureHistory = std::make_unique<vk::Buffer>(::handle<VkBuffer>(30));
        owner.m_histogramPipeline = std::make_unique<vk::Pipeline>(::handle<VkPipeline>(40));
        owner.m_averagePipeline = std::make_unique<vk::Pipeline>(::handle<VkPipeline>(41));
        pipeline.m_autoExposurePass = &owner; pipeline.m_hdrPass = &hdr;
        pipeline.m_neutralExposureBuffer = std::make_unique<vk::Buffer>(::handle<VkBuffer>(31));
    }
    void images(vk::RenderGraph& g) const {
        for (unsigned i = 0; i < 2; ++i) g.registerImage(names[i].nameHDRTarget, hdr.targets[i].image, VK_IMAGE_ASPECT_COLOR_BIT,
            {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, compute, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT});
    }
};
bool hasBarrier(const vk::RenderGraph& g, std::size_t pass, VkBuffer b, VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess, VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    const auto& list = Access::buffers(g, pass);
    return std::any_of(list.begin(), list.end(), [&](const VkBufferMemoryBarrier2& x) {
        return x.buffer == b && (x.srcStageMask & srcStage) == srcStage && (x.srcAccessMask & srcAccess) == srcAccess &&
               (x.dstStageMask & dstStage) == dstStage && (x.dstAccessMask & dstAccess) == dstAccess;
    });
}
void invalid(Fixture& f, const char* label) {
    vk::RenderGraph graph(rendererFrameGraphCapacity());
    f.images(graph);
    const auto resources = Access::resources(graph).size();
    bool threw = false;
    try { f.pipeline.registerExposurePasses(graph, f.frame, f.views); } catch (const std::exception&) { threw = true; }
    check(threw && Access::passes(graph) == 0 && Access::resources(graph).size() == resources, label);
}
template<class Setup>
void rejectPending(Setup setup, const std::string& label) {
    Fixture f; vk::RenderGraph g(rendererFrameGraphCapacity()); f.images(g);
    g.addPass("earlier scene").read(f.names[0].nameHDRTarget, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        compute, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT).build();
    g.markStageBoundary(0);
    setup(f, g);
    const auto before = Access::snapshot(g);
    bool rejected = false;
    try { f.pipeline.validateExposureGraphFamily(g, f.frame, f.views); }
    catch (const std::exception&) { rejected = true; }
    check(rejected && Access::snapshot(g) == before, label + ": query rejected without mutation");
    rejected = false;
    try { f.pipeline.registerExposurePasses(g, f.frame, f.views); }
    catch (const std::exception&) { rejected = true; }
    check(rejected, label + ": registration must reject");
    check(Access::snapshot(g) == before, label + ": mutated before refusal");
}
void checkBufferPreflight(bool onlyHistory = false) {
    for (std::size_t i = 0; i < 3; ++i) {
        if (onlyHistory && i != 1) continue;
        rejectPending([i](Fixture&, vk::RenderGraph& g) {
            g.registerImage(kExposureBufferNames[i], ::handle<VkImage>(900 + i));
        }, onlyHistory ? "buffer-preflight" : "buffer wrong kind " + std::to_string(i));
        if (onlyHistory) continue;
        rejectPending([i](Fixture&, vk::RenderGraph& g) {
            g.registerBuffer(kExposureBufferNames[i], ::handle<VkBuffer>(900 + i), kExposureBufferEntries[i]);
        }, "buffer wrong handle " + std::to_string(i));
        rejectPending([i](Fixture& f, vk::RenderGraph& g) {
            const auto buffers = f.pipeline.exposureGraphBuffers(f.frame.frameIndex);
            g.registerBuffer(kExposureBufferNames[i], buffers[i], kExposureBufferEntries[i], 0, sizeof(float));
        }, "buffer wrong range " + std::to_string(i));
        rejectPending([i](Fixture& f, vk::RenderGraph& g) {
            const auto buffers = f.pipeline.exposureGraphBuffers(f.frame.frameIndex);
            auto state = kExposureBufferEntries[i]; state.stageMask ^= VK_PIPELINE_STAGE_2_HOST_BIT;
            g.registerBuffer(kExposureBufferNames[i], buffers[i], state);
        }, "buffer wrong entry state " + std::to_string(i));
        rejectPending([i](Fixture& f, vk::RenderGraph& g) {
            const auto buffers = f.pipeline.exposureGraphBuffers(f.frame.frameIndex);
            g.registerBuffer("occupied", buffers[i], kExposureBufferEntries[i], 4, sizeof(float));
        }, "buffer physical alias " + std::to_string(i));
        rejectPending([i](Fixture& f, vk::RenderGraph&) {
            f.names[1].nameTarget = kExposureBufferNames[i];
        }, "output exposure name " + std::to_string(i));
    }
    if (onlyHistory) return;
    for (unsigned pair = 0; pair < 3; ++pair) {
        rejectPending([pair](Fixture& f, vk::RenderGraph&) {
            if (pair == 0) f.owner.m_exposureHistory->value = f.owner.m_exposureBuffers[0]->value;
            if (pair == 1) f.owner.m_histogramBuffers[0]->value = f.owner.m_exposureBuffers[0]->value;
            if (pair == 2) f.owner.m_histogramBuffers[0]->value = f.owner.m_exposureHistory->value;
        }, "pending buffer alias " + std::to_string(pair));
    }
    for (unsigned mode : {0u, 1u, 2u}) {
        const bool hasOwner = mode == 2;
        Fixture f; f.pipeline.enabled = false;
        if (!hasOwner) f.pipeline.m_autoExposurePass = nullptr;
        vk::RenderGraph g(rendererFrameGraphCapacity());
        // An inactive conditional name neither reserves an image name nor an output name.
        const auto unused = mode == 0 ? kExposureHistory : kExposureHistogram;
        f.names[1].nameTarget = unused;
        g.registerImage(unused, ::handle<VkImage>(920));
        const auto before = Access::snapshot(g);
        f.pipeline.validateExposureGraphFamily(g, f.frame, f.views);
        check(Access::snapshot(g) == before, "inactive exposure name preflight is read-only");
        f.pipeline.registerExposurePasses(g, f.frame, f.views);
        check(Access::passes(g) == (hasOwner ? 1u : 0u), "inactive exposure name accepted");
    }
    {
        Fixture f; vk::RenderGraph g(rendererFrameGraphCapacity()); f.images(g);
        f.names[1].nameTarget = f.names[0].nameTarget; // shared SBS output
        f.pipeline.registerExposurePasses(g, f.frame, f.views);
        check(Access::passes(g) == 5 && Access::pass(g, 3).name == "Shared_AutoExposureReduce",
              "shared SBS exposure uses one family reduction");
    }
    {
        Fixture f; vk::RenderGraph g; f.images(g);
        const auto buffers = f.pipeline.exposureGraphBuffers(f.frame.frameIndex);
        auto producer = kExposureBufferEntries[0]; producer.stageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        g.registerBuffer(kExposureBufferNames[0], buffers[0], producer);
        const auto before = Access::snapshot(g);
        f.pipeline.validateExposureGraphFamily(g, f.frame, f.views);
        check(Access::snapshot(g) == before, "dynamic preflight preserves producer state");
        f.pipeline.registerExposurePasses(g, f.frame, f.views);
        const auto after = Access::snapshot(g);
        check(after.resources.at(2) == before.resources.at(2), "dynamic registration preserves producer state");
        check(Access::passes(g) == 5, "dynamic matching buffer accepts exposure family");
    }
}
void checkGraphAdmission() {
    const vk::ResourceState color{VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, compute,
                                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT};
    for (std::string_view kind : {"image", "name", "aspect", "kind", "epoch"}) {
        Fixture f;
        vk::RenderGraph g(rendererFrameGraphCapacity());
        g.registerImage(f.names[0].nameHDRTarget, f.hdr.targets[0].image, VK_IMAGE_ASPECT_COLOR_BIT, color);
        if (kind == "kind") {
            g.registerBuffer(f.names[1].nameHDRTarget, ::handle<VkBuffer>(91));
        } else {
            const auto image = kind == "image" ? ::handle<VkImage>(92) : f.hdr.targets[1].image;
            const auto aspect = kind == "aspect" ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
            auto state = color; state.aspectMask = aspect;
            g.registerImage(f.names[1].nameHDRTarget, image, aspect, state);
        }
        if (kind == "name") f.names[1].nameHDRTarget = "missing-hdr";
        if (kind == "epoch") {
            g.reset();
            g.registerImage(f.names[0].nameHDRTarget, f.hdr.targets[0].image, VK_IMAGE_ASPECT_COLOR_BIT, color);
        }
        const auto resources = Access::resources(g).size();
        const auto passes = Access::passes(g);
        bool threw = false;
        try { f.pipeline.registerExposurePasses(g, f.frame, f.views); } catch (const std::exception&) { threw = true; }
        check(threw, "graph wrong " + std::string(kind) + ": expected rejection");
        check(Access::resources(g).size() == resources && Access::passes(g) == passes,
              "graph wrong " + std::string(kind) + ": exposure mutated before rejection");
        check(g.requireImageBinding(f.names[0].nameHDRTarget, f.hdr.targets[0].image,
                                    VK_IMAGE_ASPECT_COLOR_BIT) != vk::kInvalidResourceID,
              "first eye binding changed on rejection");
    }
    for (bool wrongSampler : {false, true}) {
        Fixture f; vk::RenderGraph g(rendererFrameGraphCapacity()); f.images(g);
        if (wrongSampler) f.owner.m_boundDescriptors[1].sampler = ::handle<VkSampler>(99);
        else f.owner.m_boundDescriptors[1].view = ::handle<VkImageView>(99);
        const auto resources = Access::resources(g).size();
        bool threw = false;
        try { f.pipeline.registerExposurePasses(g, f.frame, f.views); } catch (const std::exception&) { threw = true; }
        check(threw && Access::passes(g) == 0 && Access::resources(g).size() == resources,
              wrongSampler ? "initialized descriptor sampler must reject before graph mutation"
                           : "initialized descriptor view must reject before graph mutation");
    }
    {
        Fixture f; vk::RenderGraph g(rendererFrameGraphCapacity());
        f.pipeline.enabled = false;
        f.pipeline.registerExposurePasses(g, f.frame, f.views);
        check(Access::passes(g) == 1, "disabled exposure must not require HDR graph inputs");
    }
    {
        Fixture f; vk::RenderGraph g(rendererFrameGraphCapacity()); f.images(g);
        f.pipeline.m_initializationAttempted = false; f.pipeline.m_initialized = false;
        f.owner.m_boundDescriptors[1].view = ::handle<VkImageView>(99);
        // Independent pre-initialization owners supply their own graph bindings.
        f.hdr.targets[1].image = ::handle<VkImage>(92);
        f.pipeline.registerExposurePasses(g, f.frame, f.views);
        check(Access::passes(g) == 5, "pre-initialization owner retains independent bindings");
    }
}
void checkStereo() {
    Fixture f; vk::RenderGraph g(rendererFrameGraphCapacity()); f.images(g);
    f.pipeline.m_runtimeSettings.autoExposureSpeed = 0.5f;
    f.pipeline.m_runtimeSettings.autoExposureBrightenSpeed = 0.25f;
    f.pipeline.m_runtimeSettings.autoExposureDarkenSpeed = 4.0f;
    f.pipeline.m_runtimeSettings.autoExposureMinGain = 0.25f;
    f.pipeline.m_runtimeSettings.autoExposureMaxGain = 8.0f;
    f.pipeline.m_runtimeSettings.autoExposureTargetLuminance = 0.09f;
    commands.clear();
    f.pipeline.registerExposurePasses(g, f.frame, f.views);
    check(commands.empty(), "declaration must not record GPU commands");
    check(Access::passes(g) == 5, "stereo pass count");
    const std::array<std::string_view, 5> expected{"Shared_AutoExposurePrepare", "eye0", "eye1", "Shared_AutoExposureReduce", "Shared_AutoExposurePublish"};
    for (std::size_t i = 0; i < expected.size(); ++i) check(Access::pass(g, i).name == expected[i], "stereo pass order");
    g.addPass("consumer").readBuffer(kExposureValue, fragment, sr).build();
    g.compile();
    const auto hist = ::handle<VkBuffer>(20), slot = ::handle<VkBuffer>(10), history = ::handle<VkBuffer>(30);
    check(hasBarrier(g, 1, hist, transfer, tw, compute, sr | sw), "prepare-to-eye histogram dependency");
    check(hasBarrier(g, 2, hist, compute, sw, compute, sr | sw), "eye-to-eye histogram dependency");
    check(hasBarrier(g, 3, hist, compute, sw, compute, sr | sw), "eye-to-reduction histogram dependency");
    check(hasBarrier(g, 3, slot, transfer, tw, compute, sr | sw), "seed-to-reduction dependency");
    check(hasBarrier(g, 4, slot, compute, sw, transfer, tr), "reduction-to-publish dependency");
    check(hasBarrier(g, 4, history, transfer, tr, transfer, tw), "history read-to-write dependency");
    check(hasBarrier(g, 5, slot, compute, sw, fragment, sr), "reduction-to-fragment dependency");
    f.pipeline.m_runtimeSettings.autoExposureMinLogLum = -2; f.pipeline.m_runtimeSettings.autoExposureMaxLogLum = 2; f.frame.deltaSeconds = 0.2;
    f.pipeline.m_runtimeSettings.autoExposureSpeed = 9.0f;
    f.pipeline.m_runtimeSettings.autoExposureBrightenSpeed = 9.0f;
    f.pipeline.m_runtimeSettings.autoExposureDarkenSpeed = 0.0f;
    f.pipeline.m_runtimeSettings.autoExposureMinGain = 0.5f;
    f.pipeline.m_runtimeSettings.autoExposureMaxGain = 4.0f;
    f.pipeline.m_runtimeSettings.autoExposureTargetLuminance = 0.72f;
    commands.clear(); pushes.clear(); g.execute(::handle<VkCommandBuffer>(1));
    check(pushes.size() == 3 && pushes[0].minLogLum == -8 && pushes[0].inverseLogLumRange == 1.0f / 12.0f &&
          pushes[2].minLogLum == -8 && pushes[2].inverseLogLumRange == 1.0f / 12.0f &&
          std::abs(pushes[2].timeDelta - 0.016f) < 1e-6f &&
          pushes[2].adaptationSpeed == 0.25f && pushes[2].darkeningSpeed == 4.0f &&
          pushes[2].minimumGain == 0.25f && pushes[2].maximumGain == 8.0f &&
          pushes[0].targetLuminance == 0.09f &&
          pushes[2].targetLuminance == 0.09f,
          "declared exposure inputs must stay frozen");
    check(samePush(pushes[0], pushes[2]) && samePush(pushes[1], pushes[2]),
          "shared family exposure snapshot");
    std::vector<Command> ops; for (auto c : commands) if (c.op != 'B') ops.push_back(c);
    check(ops.size() == 6, "stereo command count");
    check(ops[0].op == 'C' && ops[0].a == 30 && ops[0].b == 10, "seed history identity");
    check(ops[1].op == 'F' && ops[1].a == 20 && ops[1].b == 1024 && ops[1].c == 0, "one histogram reset");
    check(ops[2].op == 'D' && ops[2].a == 40 && ops[2].b == 100 && ops[2].c == ((2u << 16) | 3u), "first eye dispatch");
    check(ops[3].op == 'D' && ops[3].a == 40 && ops[3].b == 101 && ops[3].c == ((2u << 16) | 3u), "second eye dispatch");
    check(ops[4].op == 'D' && ops[4].a == 41 && ops[4].b == 100, "single reduction");
    check(ops[5].op == 'C' && ops[5].a == 10 && ops[5].b == 30, "publish history identity");
    check(f.owner.m_exposureSlotNeutral[0] == 0 && f.owner.m_pendingNeutralFill[0] == 0, "recording must invalidate neutral observation");
}
int main(int argc, char** argv) try {
    const std::string_view only = argc > 1 ? argv[1] : "";
    if (only.empty() || only == "stereo") checkStereo();
    if (only.empty() || only == "graph-admission") checkGraphAdmission();
    if (only.empty() || only == "buffer-preflight") checkBufferPreflight(only == "buffer-preflight");
    if (!only.empty()) return 0;
    {
        Fixture f; f.views[0].viewCount = 1; vk::RenderGraph g(rendererFrameGraphCapacity()); f.images(g);
        f.pipeline.registerExposurePasses(g, f.frame, std::span<const FrameViewContext>(f.views.data(), 1)); g.compile();
        commands.clear(); g.execute(::handle<VkCommandBuffer>(1));
        check(std::count_if(commands.begin(), commands.end(), [](auto c) { return c.op == 'F'; }) == 1 &&
              std::count_if(commands.begin(), commands.end(), [](auto c) { return c.op == 'D'; }) == 2, "mono reset and dispatch");
    }
    {
        Fixture f; f.frame.frameIndex = 1; vk::RenderGraph g(rendererFrameGraphCapacity()); f.images(g);
        f.pipeline.registerExposurePasses(g, f.frame, f.views); g.compile(); commands.clear(); g.execute(::handle<VkCommandBuffer>(1));
        std::vector<Command> copies; for (auto c : commands) if (c.op == 'C') copies.push_back(c);
        check(copies.size() == 2 && copies[0].a == 30 && copies[0].b == 11 && copies[1].a == 11 && copies[1].b == 30, "alternating frame history identity");
    }
    {
        Fixture f; f.pipeline.enabled = false; vk::RenderGraph g(rendererFrameGraphCapacity());
        f.pipeline.registerExposurePasses(g, f.frame, f.views); g.compile(); commands.clear(); g.execute(::handle<VkCommandBuffer>(1));
        std::vector<Command> ops; for (auto c : commands) if (c.op != 'B') ops.push_back(c);
        check(ops.size() == 1 && ops[0].op == 'C' && ops[0].a == 30 && ops[0].b == 10, "disabled resident retains history");
        f.pipeline.m_autoExposurePass = nullptr; vk::RenderGraph absent(rendererFrameGraphCapacity());
        f.pipeline.registerExposurePasses(absent, f.frame, f.views);
        check(Access::passes(absent) == 0 && Access::resources(absent).size() == 1 && Access::resources(absent)[0].buffer == ::handle<VkBuffer>(31), "absent owner uses neutral buffer");
    }
    {
        Fixture f;
        for (float speed : {0.0f, 1.5f, 3.0f}) {
            f.pipeline.m_runtimeSettings.autoExposureSpeed = speed;
            vk::RenderGraph g(rendererFrameGraphCapacity()); f.images(g);
            f.pipeline.registerExposurePasses(g, f.frame, f.views);
            g.compile(); pushes.clear(); g.execute(::handle<VkCommandBuffer>(1));
            check(pushes.size() == 3 && pushes.back().adaptationSpeed == speed &&
                  pushes.back().darkeningSpeed == speed && pushes.back().minimumGain == 0.01f &&
                  pushes.back().maximumGain == 64.0f,
                  "next family must observe the new rate");
        }
        f.pipeline.m_runtimeSettings.autoExposureBrightenSpeed = 0.0f;
        f.pipeline.m_runtimeSettings.autoExposureDarkenSpeed = 8.0f;
        f.pipeline.m_runtimeSettings.autoExposureMinGain = 0.5f;
        f.pipeline.m_runtimeSettings.autoExposureMaxGain = 4.0f;
        vk::RenderGraph g(rendererFrameGraphCapacity()); f.images(g);
        f.pipeline.registerExposurePasses(g, f.frame, f.views);
        g.compile(); pushes.clear(); g.execute(::handle<VkCommandBuffer>(1));
        check(pushes.back().adaptationSpeed == 0.0f && pushes.back().darkeningSpeed == 8.0f &&
              pushes.back().minimumGain == 0.5f && pushes.back().maximumGain == 4.0f,
              "next family must observe independent rates");
    }
    {
        Fixture f;
        const auto cmd = ::handle<VkCommandBuffer>(1);
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const auto expected = pbr::packAutoExposurePushConstants(-4, 6, 0.5f, nan,
                                                               -1.0f, nan, {8.0f, 2.0f});
        pushes.clear();
        f.owner.execute(cmd, 0, 0.5f, {33,49}, true, -4, 6, nan, -1.0f, nan, {8.0f, 2.0f});
        check(pushes.size() == 2 && samePush(pushes[0], expected) && samePush(pushes[1], expected),
              "direct shared sanitized snapshot");
        pushes.clear();
        f.owner.recordCompute(cmd, 0, 0.5f, {33,49}, true, -4, 6, nan, -1.0f, nan, {8.0f, 2.0f});
        check(pushes.size() == 2 && samePush(pushes[0], expected) && samePush(pushes[1], expected),
              "recordCompute shared sanitized snapshot");
        pushes.clear(); commands.clear();
        f.owner.executeHistogram(cmd, 0, 1, {33,49}, -4, 6);
        check(pushes.size() == 1 && samePush(pushes[0], pbr::packAutoExposurePushConstants(-4, 6, 0)),
              "scalar histogram adapter parity");
        check(commands.size() == 1 && commands[0].op == 'D' &&
              commands[0].b == 101 && commands[0].c == ((3u << 16) | 4u),
              "histogram rounded groups and selected eye");
        pushes.clear();
        f.owner.executeAverage(cmd, 0, 0.5f, -4, 6, nan, -1.0f, nan, {8.0f, 2.0f});
        check(pushes.size() == 1 && samePush(pushes[0], expected), "scalar reduction adapter parity");
        pushes.clear(); commands.clear();
        f.owner.m_prepared = false;
        f.owner.recordHistogram(cmd, 0, 1, {33,49}, expected);
        f.owner.recordAverage(cmd, 0, expected);
        check(pushes.empty() && commands.empty(), "unprepared packed recorder refusal");
    }
    {
        Fixture f;
        pushes.clear();
        f.owner.execute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, true, -8, 4);
        check(!pushes.empty() && pushes.back().adaptationSpeed == 2.0f,
              "direct default rate compatibility");
        f.owner.execute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, true, -8, 4, 0.125f);
        check(pushes.back().adaptationSpeed == 0.125f, "direct authored rate");
        f.owner.recordCompute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, true, -8, 4, 0.75f);
        check(pushes.back().adaptationSpeed == 0.75f, "recordCompute authored rate");
        f.owner.recordCompute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48});
        check(pushes.back().adaptationSpeed == 2.0f, "recordCompute default rate compatibility");
        f.owner.execute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, true, -8, 4,
                        2.0f, 0.25f, 4.0f);
        check(pushes.back().adaptationSpeed == 0.25f && pushes.back().darkeningSpeed == 4.0f,
              "direct independent rates");
        f.owner.recordCompute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, true, -8, 4,
                              2.0f, 0.0f, 6.0f);
        check(pushes.back().adaptationSpeed == 0.0f && pushes.back().darkeningSpeed == 6.0f,
              "recordCompute independent rates");
        f.owner.execute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, true, -8, 4,
                        2.0f, std::nullopt, std::nullopt, {0.25f, 6.0f});
        check(pushes.back().minimumGain == 0.25f && pushes.back().maximumGain == 6.0f,
              "direct gain limits");
        f.owner.recordCompute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, true, -8, 4,
                              2.0f, std::nullopt, std::nullopt, {0.5f, 8.0f});
        check(pushes.back().minimumGain == 0.5f && pushes.back().maximumGain == 8.0f,
              "recordCompute gain limits");
        f.owner.execute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, true, -8, 4,
                        2.0f, std::nullopt, std::nullopt, {-1.0f, 8.0f});
        check(pushes.back().minimumGain == 0.01f && pushes.back().maximumGain == 64.0f,
              "invalid direct gain pair uses defaults");
        f.owner.execute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, true, -8, 4, -1.0f);
        check(pushes.back().adaptationSpeed == 0.0f, "direct negative rate sanitation");
        f.owner.execute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, true, -8, 4,
                        std::numeric_limits<float>::quiet_NaN());
        check(pushes.back().adaptationSpeed == 2.0f, "direct nonfinite rate sanitation");
    }
    {
        Fixture f; f.owner.m_exposureSlotNeutral[0] = 0; commands.clear();
        f.owner.execute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, false, -8, 4);
        std::vector<Command> ops; for (auto c : commands) if (c.op != 'B') ops.push_back(c);
        check(ops.size() == 1 && ops[0].op == 'F' && ops[0].a == 10 && ops[0].b == sizeof(float) && ops[0].c == 0x3f800000u, "direct disabled neutral only");
        f.owner.settleFrame(0, false); check(f.owner.m_exposureSlotNeutral[0] == 0, "rejected neutral cannot publish");
        f.owner.execute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, false, -8, 4); f.owner.settleFrame(0, true);
        check(f.owner.m_exposureSlotNeutral[0] == 1, "accepted neutral restores observation");
        f.owner.execute(::handle<VkCommandBuffer>(1), 0, 0.016f, {32,48}, false, -8, 4); f.owner.seedExposure(::handle<VkCommandBuffer>(1), 0); f.owner.settleFrame(0, true);
        check(f.owner.m_exposureSlotNeutral[0] == 0, "seed cancels stale neutral settlement");
    }
    { Fixture f; f.views[1].resourceViewSlot = 0; invalid(f, "duplicate second eye"); }
    { Fixture f; f.owner.m_boundDescriptors[1].view = VK_NULL_HANDLE; invalid(f, "stale second eye HDR descriptor"); }
    { Fixture f; f.owner.m_exposureHistory.reset(); invalid(f, "missing history"); }
    { Fixture f; f.owner.m_prepared = false; invalid(f, "unprepared owner"); }
    { Fixture f; f.pipeline.m_autoExposurePass = nullptr; invalid(f, "enabled absent owner"); }
    { Fixture f; f.pipeline.m_runtimeSettings.autoExposureMaxLogLum = -8; invalid(f, "invalid metering range"); }
    { Fixture f; f.frame.deltaSeconds = std::numeric_limits<double>::quiet_NaN(); invalid(f, "invalid metering delta"); }
    std::cout << "exposure family graph and owner fixture passed\n"; return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
