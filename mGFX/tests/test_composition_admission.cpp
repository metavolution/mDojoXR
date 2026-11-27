// Actual composition/coordinator bodies against RenderGraph and native-owner doubles.
#include "mgfx/PresentationResourceKey.h"
#include "vk/RenderGraph.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <tuple>
#include <vector>

template<class T> T fake(std::uintptr_t n) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>(n);
    else return static_cast<T>(n);
}
namespace mgfx {
struct FrameViewNames {
    std::string nameTarget, nameDepth, nameVolumetricFogAccum, namePostComposedTarget,
        namePostComposition, namePostProcess, nameBloomTarget, nameNormal, nameHDRTarget, nameTAA;
};
struct FrameViewContext {
    unsigned resourceViewSlot = 0, viewCount = 2, targetGeneration = 7;
    const FrameViewNames* names = nullptr;
    VkImage targetImage = VK_NULL_HANDLE; VkImageView targetImageView = VK_NULL_HANDLE;
    VkExtent2D extent{10, 10};
    bool useXR = false;
    struct { bool postReadsDepth = false; struct { VkImage image = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; } depth, normal; } sceneTargets;
    struct { vk::ResourceID resource = 0; VkImage image = VK_NULL_HANDLE; VkImageView imageView = VK_NULL_HANDLE; VkSampler sampler = VK_NULL_HANDLE; } fogVolume;
    int postTime = 0;
};
struct FrameRenderPlan { bool writeNormalGBuffer = false; };
enum class FogMode { None, Froxel };
namespace vk {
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
        for (const auto& r : g.m_resources) result.resources.emplace_back(r.name, r.type, r.image, r.buffer, r.bufferOffset, r.bufferSize, r.imageAspectMask, state(r.initialState), state(r.currentState), r.registrationEpoch);
        return result;
    }
    static bool readsColor(const RenderGraph& g, std::string_view pass, ResourceID id) {
        for (std::size_t i = 0; i < g.m_passCount; ++i) {
            if (g.m_passes[i].name != pass) continue;
            for (const auto& read : g.m_passes[i].reads)
                if (read.first == id && read.second.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT) return true;
        }
        return false;
    }
};
struct FrameContext { unsigned frameIndex = 0; double totalSeconds = 0; };
struct Image { VkImage i; VkImageView v; VkSampler s; unsigned w = 10, h = 10; VkImage handle() const { return i; } VkImageView view() const { return v; } VkSampler sampler() const { return s; } unsigned width() const { return w; } unsigned height() const { return h; } };
}
struct TestGraph : vk::RenderGraph {
    TestGraph() : vk::RenderGraph(vk::RenderGraphCapacity{}) {}
    explicit TestGraph(std::nullptr_t) : vk::RenderGraph() {}
    unsigned markers = 0, targets = 0;
    void markStageBoundary(std::uint32_t n) noexcept { ++markers; vk::RenderGraph::markStageBoundary(n); }
    vk::ResourceID registerImage(std::string_view n, VkImage i, VkImageAspectFlags a, vk::ResourceState s) {
        ++targets; return vk::RenderGraph::registerImage(n, i, a, s);
    }
};
struct HDR {
    struct Target { VkImage image = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; VkExtent2D extent{10,10}; };
    std::array<Target, 2> colors{{{fake<VkImage>(10), fake<VkImageView>(11), {10,10}}, {fake<VkImage>(20), fake<VkImageView>(21), {10,10}}}},
        depths{{{fake<VkImage>(30), fake<VkImageView>(31), {10,10}}, {fake<VkImage>(40), fake<VkImageView>(41), {10,10}}}};
    std::array<Target, 4> normals{{{fake<VkImage>(700), fake<VkImageView>(710), {10,10}},
        {fake<VkImage>(701), fake<VkImageView>(711), {10,10}},
        {fake<VkImage>(702), fake<VkImageView>(712), {10,10}},
        {fake<VkImage>(703), fake<VkImageView>(713), {10,10}}}};
    struct Config { VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT; } cfg;
    VkSampler colorSampler = fake<VkSampler>(50), depthSamplerHandle = fake<VkSampler>(60), normalSamplerHandle = fake<VkSampler>(720);
    const Target& hdrTarget(unsigned, unsigned v) const { return colors.at(v); }
    const Target& depthTarget(unsigned, unsigned v) const { return depths.at(v); }
    const Target& normalTarget(unsigned frame, unsigned v) const { return normals.at(PresentationResourceKey{frame,v}.index(2)); }
    VkSampler hdrSampler() const { return colorSampler; }
    VkSampler depthSampler() const { return depthSamplerHandle; }
    VkSampler normalSampler() const { return normalSamplerHandle; }
    const Config& config() const { return cfg; }
};
struct TAA {
    std::array<bool, 2> bypass{true, true};
    bool isBypassed(unsigned, unsigned v) const { return bypass.at(v); }
    VkImage resolvedImage(unsigned, unsigned v) const { return fake<VkImage>(100 + v * 2); }
    VkImageView resolvedTarget(unsigned, unsigned v) const { return fake<VkImageView>(101 + v * 2); }
    struct Shape { VkExtent2D storageExtent(unsigned) const { return {10,10}; } };
    Shape targetShape() const { return {}; }
};
struct Post {
    std::array<VkImageView, 2> colorViews{fake<VkImageView>(11), fake<VkImageView>(21)};
    std::array<VkSampler, 2> colorSamplers{fake<VkSampler>(50), fake<VkSampler>(50)};
    std::array<VkImageView, 4> normalViews{fake<VkImageView>(710), fake<VkImageView>(711), fake<VkImageView>(712), fake<VkImageView>(713)};
    std::array<VkSampler, 4> normalSamplers{fake<VkSampler>(720), fake<VkSampler>(720), fake<VkSampler>(720), fake<VkSampler>(720)};
    unsigned begin = 0, writes = 0, descriptorWrites = 0, exposureWrites = 0;
    std::array<bool, 4> ready{true, true, true, true};
    std::array<unsigned, 4> generations{7, 7, 7, 7};
    std::array<vk::Image, 4> intermediates{{
        {fake<VkImage>(800), fake<VkImageView>(810), fake<VkSampler>(820)},
        {fake<VkImage>(801), fake<VkImageView>(811), fake<VkSampler>(820)},
        {fake<VkImage>(802), fake<VkImageView>(812), fake<VkSampler>(820)},
        {fake<VkImage>(803), fake<VkImageView>(813), fake<VkSampler>(820)}}};
    bool composed = false;
    int failPrepare = -1, failExposure = -1;
    std::array<VkImageView, 2> depthViews{}; std::array<VkSampler, 2> depthSamplers{};
    int preparedSnapshot = 123;
    // One observation per resolveCompositionInputs call, including failed admissions.
    mutable std::vector<std::tuple<unsigned, unsigned, VkImageView, VkSampler>> hdrQueries;
    bool hasHdrDescriptor(PresentationResourceKey k, VkImageView v, VkSampler s) const {
        hdrQueries.emplace_back(k.frameSlot, k.viewSlot, v, s);
        return s && colorSamplers.at(k.viewSlot) == s && colorViews.at(k.viewSlot) == v;
    }
    bool hasNormalsDescriptor(PresentationResourceKey k, VkImageView v, VkSampler s) const {
        const auto index = k.index(2);
        return v && s && normalViews.at(index) == v && normalSamplers.at(index) == s;
    }
    void validateViewInputs(PresentationResourceKey, const FrameViewContext&) const {}
    void validatePreparedView(PresentationResourceKey k, const FrameViewContext& view) const {
        const auto i = k.index(2);
        if (!ready.at(i) || generations.at(i) != view.targetGeneration)
            throw std::logic_error("fake post snapshot unavailable");
    }
    void beginFrame(unsigned frame) { ++begin; preparedSnapshot = -1; for (unsigned v = 0; v < 2; ++v) ready.at(PresentationResourceKey{frame, v}.index(2)) = false; }
    template<class P, class S> void prepareView(PresentationResourceKey k, const FrameViewContext& view, P, S) {
        ++writes; preparedSnapshot = 456;
        if (static_cast<int>(k.viewSlot) == failPrepare) throw std::runtime_error("injected prepare failure");
        const auto i = k.index(2); generations.at(i) = view.targetGeneration; ready.at(i) = true;
    }
    void recordExposureInputs(PresentationResourceKey k, bool, float, float, bool) { ++exposureWrites; if (static_cast<int>(k.viewSlot) == failExposure) throw std::runtime_error("injected exposure failure"); }
    void updateFroxelFogDescriptor(unsigned, unsigned, VkImageView, VkSampler) { ++descriptorWrites; }
    void updateDepthDescriptor(unsigned, unsigned v, VkImageView view, VkSampler sampler) { ++descriptorWrites; depthViews.at(v) = view; depthSamplers.at(v) = sampler; }
    const vk::Image* composedTarget(PresentationResourceKey k) const { return composed ? &intermediates.at(k.index(2)) : nullptr; }
    void executeCompositionView(VkCommandBuffer, PresentationResourceKey) {}
    template<class T> void executeView(VkCommandBuffer, PresentationResourceKey, T) {}
};
struct BloomPass {
    struct Output { VkImage image; };
    std::array<VkImage, 4> outputs{fake<VkImage>(400), fake<VkImage>(401), fake<VkImage>(402), fake<VkImage>(403)};
    std::array<VkImageView, 4> sources{fake<VkImageView>(11), fake<VkImageView>(21), fake<VkImageView>(11), fake<VkImageView>(21)};
    std::array<VkExtent2D, 4> extents{{{10,10}, {10,10}, {10,10}, {10,10}}};
    mutable unsigned checks = 0;
    Output rawOutput(unsigned frame, unsigned view) const { return {outputs.at(PresentationResourceKey{frame,view}.index(2))}; }
    Output prepareView(unsigned frame, unsigned view, VkImageView source, VkExtent2D extent) const {
        ++checks;
        const auto key = PresentationResourceKey{frame,view}.index(2);
        if (!source || sources.at(key) != source || extents.at(key).width != extent.width || extents.at(key).height != extent.height || !outputs.at(key))
            throw std::logic_error("Bloom test owner: invalid source or output");
        return rawOutput(frame,view);
    }
};
struct TextPass {};
struct ExposureBuffer {
    VkBuffer value = VK_NULL_HANDLE;
    VkBuffer handle() const { return value; }
};
struct ExposureOwner {
    ExposureBuffer* value;
    ExposureBuffer* history;
    ExposureBuffer* histogram;
    ExposureBuffer* getExposureBuffer(unsigned) const { return value; }
    ExposureBuffer* getExposureHistoryBuffer() const { return history; }
    ExposureBuffer* getHistogramBuffer(unsigned) const { return histogram; }
};
#include "composition_constants.inc"
bool requiresPostProcessTime(bool, int) { return true; }
FogMode resolveViewFogMode(const vk::FrameContext&, const FrameViewContext& v) { return v.fogVolume.image ? FogMode::Froxel : FogMode::None; }
struct PostProcessPipeline {
    struct ColorSource {
        enum class Kind { HDR, TAA } kind; VkImage image; VkImageView view; VkExtent2D extent;
        const std::string& resourceName(const FrameViewNames& n) const { return kind == Kind::HDR ? n.nameHDRTarget : n.nameTAA; }
    };
    struct CompositionInputs { ColorSource color{}; VkImage depthImage = VK_NULL_HANDLE; VkImageView depthView = VK_NULL_HANDLE; VkSampler depthSampler = VK_NULL_HANDLE; };
    struct Config { unsigned framesInFlight = 2, viewCapacity = 2; vk::Image* blackStubHDR = nullptr; struct { bool normalGBuffer = false; } attachments; } m_config;
    struct Ownership { bool taaPass = true, bloomPass = false; } m_ownership;
    struct Settings { int fogMode = 0; float time = 0; };
    struct RuntimeSettings { float autoExposureMinLogLum = -8, autoExposureMaxLogLum = 8; } m_runtimeSettings;
    HDR* m_hdrPass; TAA* m_taaPass; Post* m_postProcessPass;
    BloomPass* m_bloomPass = nullptr;
    bool m_initialized = true, m_postEffectsNeedTime = false, exposureEnabled = false;
    unsigned m_targetGeneration = 7, exposureDeclarations = 0;
    ExposureBuffer neutral{fake<VkBuffer>(500)}, value{fake<VkBuffer>(501)}, history{fake<VkBuffer>(502)}, histogram{fake<VkBuffer>(503)};
    ExposureOwner exposureOwner{&value, &history, &histogram};
    ExposureOwner* m_autoExposurePass = nullptr;
    ExposureBuffer* m_neutralExposureBuffer = &neutral;
    ColorSource resolveColorSource(unsigned, unsigned) const;
    std::size_t validateViewKey(PresentationResourceKey) const;
    void validateViewFamily(unsigned, std::span<const FrameViewContext>) const;
    std::array<CompositionInputs, PresentationResourceKey::kMaxViews> resolveCompositionFamily(
        const vk::FrameContext&, std::span<const FrameViewContext>) const;
    void validateCompositionFamily(const vk::FrameContext&, std::span<const FrameViewContext>) const;
    void validateCompositionGraphFamily(const vk::RenderGraph&, const vk::FrameContext&, std::span<const FrameViewContext>, bool) const;
    void validateCompositionGraphInputs(const vk::RenderGraph&, const vk::FrameContext&, const FrameViewContext&, const CompositionInputs&, bool) const;
    void validateExposureGraphInputs(const vk::RenderGraph&, const vk::FrameContext&, std::span<const FrameViewContext>) const;
    std::array<VkBuffer, 3> exposureGraphBuffers(std::uint32_t) const;
    void validateExposureGraphFamily(const vk::RenderGraph&, const vk::FrameContext&, std::span<const FrameViewContext>) const;
    CompositionInputs resolveCompositionInputs(PresentationResourceKey, const FrameViewContext&) const;
    void prepareCompositionFamily(const vk::FrameContext&, std::span<const FrameViewContext>);
    const vk::Image* validatePreparedCompositionTarget(const vk::RenderGraph&, PresentationResourceKey, const FrameViewContext&) const;
    void validatePreparedCompositionGraphFamily(const vk::RenderGraph&, const vk::FrameContext&, std::span<const FrameViewContext>) const;
    void registerComposition(vk::RenderGraph&, const vk::FrameContext&, const FrameViewContext&, bool, const TextPass*);
    void validateExposureFamily(const vk::FrameContext&, std::span<const FrameViewContext>) const {}
    void registerExposurePasses(vk::RenderGraph& graph, const vk::FrameContext& fc, std::span<const FrameViewContext> views) {
        validateExposureGraphFamily(graph, fc, views);
        ++exposureDeclarations;
        const auto buffers = exposureGraphBuffers(fc.frameIndex);
        for (std::size_t i = 0; i < buffers.size(); ++i)
            if (buffers[i]) graph.registerBuffer(kExposureBufferNames[i], buffers[i], kExposureBufferEntries[i]);
    }
    int resolvePushConstants() const { return 0; }
    Settings resolveSettingsUBO(float t) const { return {0, t}; }
    bool autoExposureEnabled() const { return exposureEnabled; }
};
struct FrameOrchestrator {
    struct Deps { PresentationPath presentationPath = PresentationPath::HdrComposite; PostProcessPipeline* postPipeline; TextPass* textPass = nullptr; } m_dependencies;
    TestGraph* m_graph;
    void recordPresentationPasses(const vk::FrameContext&, std::span<const FrameViewContext>, const FrameRenderPlan&);
    void recordFinalTransitions(std::span<const FrameViewContext>) {}
};
#include "composition_admission.inc"
}
using namespace mgfx;
void check(bool v, const std::string& what) { if (!v) throw std::runtime_error(what); }
struct Fixture {
    vk::Image black{fake<VkImage>(70), fake<VkImageView>(71), fake<VkSampler>(72)}; HDR hdr; TAA taa; Post post; BloomPass bloom;
    PostProcessPipeline pipeline{{2, 2, &black}, {}, {}, &hdr, &taa, &post};
    TestGraph graph;
    FrameOrchestrator orchestrator{{PresentationPath::HdrComposite, &pipeline, nullptr}, &graph};
    vk::FrameContext frame;
    bool normalDemand = false;
    std::array<FrameViewNames, 2> names{}; std::array<FrameViewContext, 2> views{};
    Fixture() {
        for (unsigned i = 0; i < 2; ++i) {
            const auto suffix = std::to_string(i);
            names[i].nameTarget = "target" + suffix; names[i].nameDepth = "depth" + suffix;
            names[i].nameVolumetricFogAccum = "fog" + suffix; names[i].nameHDRTarget = "hdr" + suffix;
            names[i].nameTAA = "taa" + suffix; names[i].namePostProcess = "post" + suffix; names[i].nameBloomTarget = "bloom" + suffix;
            names[i].namePostComposedTarget = "composed" + suffix; names[i].namePostComposition = "composition" + suffix;
            names[i].nameNormal = "normal" + suffix;
            views[i].resourceViewSlot = i; views[i].names = &names[i];
            views[i].targetImage = fake<VkImage>(200 + i); views[i].targetImageView = fake<VkImageView>(210 + i);
            views[i].sceneTargets.depth = {hdr.depths[i].image, hdr.depths[i].view};
        }
    }
    void bind(vk::RenderGraph& destination) {
        for (unsigned i = 0; i < 2; ++i) {
            destination.registerImage(names[i].nameHDRTarget, hdr.colors[i].image);
            destination.registerImage(names[i].nameTAA, taa.resolvedImage(frame.frameIndex,i));
            destination.registerImage(names[i].nameDepth, hdr.depths[i].image, VK_IMAGE_ASPECT_DEPTH_BIT);
        }
    }
    void bind() { bind(graph); graph.addPass("scene-existing").build(); graph.vk::RenderGraph::markStageBoundary(0); }
    void enableExposure(bool adaptation = true) { pipeline.m_autoExposurePass = &pipeline.exposureOwner; pipeline.exposureEnabled = adaptation; }
    void selectTaa(unsigned i) { taa.bypass[i] = false; post.colorViews[i] = taa.resolvedTarget(frame.frameIndex,i); bloom.sources[PresentationResourceKey{frame.frameIndex,i}.index(2)] = taa.resolvedTarget(frame.frameIndex,i); }
    void enableBloom() { pipeline.m_ownership.bloomPass = true; pipeline.m_bloomPass = &bloom; }
    void bindBloom(unsigned i, VkImage image, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) {
        graph.vk::RenderGraph::registerImage(names[i].nameBloomTarget, image, aspect);
    }
    void bindBloom() { bindBloom(0,bloom.rawOutput(frame.frameIndex,0).image); bindBloom(1,bloom.rawOutput(frame.frameIndex,1).image); }
    void setupNormals(bool first = true, bool second = true) {
        normalDemand = true; pipeline.m_config.attachments.normalGBuffer = true;
        for (unsigned i = 0; i < 2; ++i) {
            const auto& normal = hdr.normalTarget(frame.frameIndex, i);
            views[i].sceneTargets.normal = {normal.image, normal.view};
            if ((i == 0 && first) || (i == 1 && second))
                graph.vk::RenderGraph::registerImage(names[i].nameNormal, normal.image, VK_IMAGE_ASPECT_COLOR_BIT);
        }
    }
    void run(unsigned count = 2) { views[0].viewCount = count; orchestrator.recordPresentationPasses(frame, std::span<const FrameViewContext>(views.data(), count), {normalDemand}); }
};
void rejectBeforeSideEffects(Fixture& f, const char* label) {
    const auto baseline = vk::RenderGraphDependencyTestAccess::snapshot(f.graph);
    const auto ready = f.post.ready;
    bool threw = false; try { f.run(); } catch (const std::exception&) { threw = true; }
    check(threw, std::string(label) + ": expected rejection");
    check(vk::RenderGraphDependencyTestAccess::snapshot(f.graph) == baseline && f.post.ready == ready && f.post.begin == 0 && f.post.writes == 0 && f.post.exposureWrites == 0 && f.post.preparedSnapshot == 123 && f.pipeline.exposureDeclarations == 0 && f.graph.markers == 0 && f.graph.targets == 0 && f.post.descriptorWrites == 0, std::string(label) + ": side effects before refusal");
}
void rejectPrepared(Fixture& f, const std::string& label) {
    const auto before = vk::RenderGraphDependencyTestAccess::snapshot(f.graph);
    bool threw = false;
    try { f.run(); } catch (const std::exception&) { threw = true; }
    check(threw, label + ": expected rejection");
    check(vk::RenderGraphDependencyTestAccess::snapshot(f.graph) == before &&
          f.graph.markers == 0 && f.graph.targets == 0 &&
          f.pipeline.exposureDeclarations == 0 && f.post.descriptorWrites == 0,
          label + ": presentation mutated before refusal");
    check(f.post.ready[0] && f.post.ready[1] && f.post.writes == 2,
          label + ": prepared family was not retained");
}
void preparationFailure(unsigned frameSlot, bool exposure) {
    Fixture f; f.frame.frameIndex = frameSlot; f.bind(); f.post.composed = true;
    const auto before = vk::RenderGraphDependencyTestAccess::snapshot(f.graph);
    if (exposure) f.post.failExposure = 1; else f.post.failPrepare = 1;
    std::string error;
    try { f.run(); } catch (const std::exception& e) { error = e.what(); }
    const std::string expected = exposure ? "injected exposure failure" : "injected prepare failure";
    check(error == expected, "family-failure: original exception");
    const auto first = PresentationResourceKey{frameSlot, 0}.index(2);
    const auto other = PresentationResourceKey{1 - frameSlot, 0}.index(2);
    check(!f.post.ready[first] && !f.post.ready[first + 1] &&
          f.post.ready[other] && f.post.ready[other + 1] && f.post.begin == 2,
          "family-failure: readiness reset");
    check(vk::RenderGraphDependencyTestAccess::snapshot(f.graph) == before &&
          f.graph.markers == 0 && f.graph.targets == 0 && f.post.descriptorWrites == 0 &&
          f.pipeline.exposureDeclarations == 0, "family-failure: presentation mutated");
    f.post.failPrepare = f.post.failExposure = -1;
    f.run();
    check(f.post.ready[first] && f.post.ready[first + 1] && f.graph.targets == 2,
          "family-failure: retry");
}
// Capture externally meaningful state separately from the observational query log.
auto familyState(const Fixture& f) {
    return std::make_tuple(vk::RenderGraphDependencyTestAccess::snapshot(f.graph),
        f.post.ready, f.post.generations, f.post.colorViews, f.post.colorSamplers,
        f.post.normalViews, f.post.normalSamplers, f.post.depthViews, f.post.depthSamplers,
        f.post.begin, f.post.writes, f.post.descriptorWrites, f.post.exposureWrites,
        f.post.preparedSnapshot, f.pipeline.m_runtimeSettings.autoExposureMinLogLum,
        f.pipeline.m_runtimeSettings.autoExposureMaxLogLum, f.pipeline.exposureDeclarations,
        f.graph.markers, f.graph.targets);
}
void familySnapshotCases(std::string_view selection) {
    const bool identities = selection.empty() || selection == "family-snapshot";
    const bool count = selection.empty() || selection == "family-resolution-count";
    const bool precedence = selection.empty() || selection == "family-error-order";
    if (identities || count) for (unsigned frameSlot : {0u, 1u}) for (bool mono : {false, true}) {
        Fixture f; f.frame.frameIndex = frameSlot; f.selectTaa(1); f.bind();
        std::array<FrameViewContext, 2> family{f.views[1], f.views[0]};
        const std::size_t size = mono ? 1 : 2;
        for (std::size_t i = 0; i < size; ++i) family[i].viewCount = size;
        // Distinct selected graph names and native handles make an ordinal/slot mix-up observable.
        const auto taaId = f.graph.requireImageBinding(f.names[1].nameTAA, fake<VkImage>(102), VK_IMAGE_ASPECT_COLOR_BIT);
        const auto hdrId = f.graph.requireImageBinding(f.names[0].nameHDRTarget, fake<VkImage>(10), VK_IMAGE_ASPECT_COLOR_BIT);
        check(taaId != hdrId && f.post.colorViews[1] == fake<VkImageView>(103) &&
              f.post.colorViews[0] == fake<VkImageView>(11), "family-snapshot: selected identities");
        const auto before = familyState(f);
        try { f.pipeline.validateCompositionGraphFamily(f.graph, f.frame, std::span(family.data(), size), false); }
        catch (const std::exception& e) { throw std::runtime_error(std::string("family-snapshot: valid family rejected: ") + e.what()); }
        check(familyState(f) == before, "family-snapshot: query mutated state");
        using Query = std::tuple<unsigned, unsigned, VkImageView, VkSampler>;
        std::vector<Query> expected{{frameSlot, 1, fake<VkImageView>(103), fake<VkSampler>(50)}};
        if (!mono) expected.emplace_back(frameSlot, 0, fake<VkImageView>(11), fake<VkSampler>(50));
        check(f.post.hdrQueries == expected, "family-resolution-count: expected one native resolution per member");
    }
    if (precedence) for (unsigned frameSlot : {0u, 1u}) {
        Fixture f; f.frame.frameIndex = frameSlot; f.selectTaa(1); f.bind();
        std::array<FrameViewContext, 2> family{f.views[1], f.views[0]};
        f.names[1].nameTAA = f.names[0].nameTAA; // Earlier graph binding has the wrong image.
        f.post.colorViews[0] = fake<VkImageView>(999); // Later native descriptor is stale.
        const auto before = familyState(f);
        std::string error;
        try { f.pipeline.validateCompositionGraphFamily(f.graph, f.frame, family, false); }
        catch (const std::exception& e) { error = e.what(); }
        check(error == "PostProcessPipeline: composition HDR descriptor is not current",
              "family-error-order: later native descriptor must win");
        check(familyState(f) == before, "family-error-order: refusal mutated state");
        f.names[1].nameTAA = "taa1"; f.post.colorViews[0] = fake<VkImageView>(11);
        f.post.hdrQueries.clear();
        const auto restored = familyState(f);
        f.pipeline.validateCompositionGraphFamily(f.graph, f.frame, family, false);
        check(familyState(f) == restored && f.post.hdrQueries.size() == 2,
              "family-error-order: restored family succeeds without mutation");
    }
}
void negativeCases(std::string_view selection) {
    auto enabled = [selection](std::string_view s) { return selection.empty() || selection == s; };
    for (std::size_t i = 0; i < 3; ++i) {
        if (enabled("exposure-buffer-kind")) {
            Fixture f; f.bind(); f.enableExposure();
            f.graph.vk::RenderGraph::registerImage(kExposureBufferNames[i], fake<VkImage>(900 + i));
            rejectBeforeSideEffects(f, "exposure-buffer-kind");
        }
        if (enabled("exposure-buffer-handle")) {
            Fixture f; f.bind(); f.enableExposure();
            f.graph.registerBuffer(kExposureBufferNames[i], fake<VkBuffer>(900 + i), kExposureBufferEntries[i]);
            rejectBeforeSideEffects(f, "exposure-buffer-handle");
        }
        if (enabled("exposure-buffer-range")) {
            Fixture f; f.bind(); f.enableExposure();
            const auto buffers = f.pipeline.exposureGraphBuffers(f.frame.frameIndex);
            f.graph.registerBuffer(kExposureBufferNames[i], buffers[i], kExposureBufferEntries[i], 4, 16);
            rejectBeforeSideEffects(f, "exposure-buffer-range");
        }
        if (enabled("exposure-buffer-alias")) {
            Fixture f; f.bind(); f.enableExposure();
            const auto buffers = f.pipeline.exposureGraphBuffers(f.frame.frameIndex);
            f.graph.registerBuffer("already-used", buffers[i], kExposureBufferEntries[i]);
            rejectBeforeSideEffects(f, "exposure-buffer-alias");
        }
        if (enabled("exposure-buffer-state")) {
            Fixture f; f.bind(); f.enableExposure();
            const auto buffers = f.pipeline.exposureGraphBuffers(f.frame.frameIndex);
            f.graph.registerBuffer(kExposureBufferNames[i], buffers[i], {});
            rejectBeforeSideEffects(f, "exposure-buffer-state");
        }
        if (enabled("exposure-target-name")) {
            Fixture f; f.bind(); f.enableExposure();
            f.names[1].nameTarget = kExposureBufferNames[i];
            rejectBeforeSideEffects(f, "exposure-target-name");
        }
    }
    if (enabled("exposure-pending-alias")) {
        Fixture f; f.bind(); f.enableExposure();
        f.pipeline.exposureOwner.history = &f.pipeline.value;
        rejectBeforeSideEffects(f, "exposure-pending-alias");
    }
    if (enabled("exposure-pending-histogram-alias")) {
        Fixture f; f.bind(); f.enableExposure();
        f.pipeline.exposureOwner.histogram = &f.pipeline.history;
        rejectBeforeSideEffects(f, "exposure-pending-histogram-alias");
    }
    if (enabled("family-failure")) for (unsigned frame : {0u, 1u}) for (bool exposure : {false, true}) preparationFailure(frame, exposure);
    if (enabled("prepared-graph")) { Fixture f; f.bind(); f.post.composed = true; f.graph.registerBuffer(f.names[1].namePostComposedTarget, fake<VkBuffer>(900)); rejectPrepared(f, "prepared-graph"); }
    if (enabled("prepared-image")) { Fixture f; f.bind(); f.post.composed = true; f.graph.vk::RenderGraph::registerImage(f.names[1].namePostComposedTarget, fake<VkImage>(900)); rejectPrepared(f, "prepared-image"); }
    if (enabled("prepared-alias")) { Fixture f; f.bind(); f.post.composed = true; f.graph.vk::RenderGraph::registerImage("occupied", f.post.intermediates[1].i); rejectPrepared(f, "prepared-alias"); }
    if (enabled("prepared-aspect")) { Fixture f; f.bind(); f.post.composed = true; f.graph.vk::RenderGraph::registerImage(f.names[1].namePostComposedTarget, f.post.intermediates[1].i, VK_IMAGE_ASPECT_DEPTH_BIT); rejectPrepared(f, "prepared-aspect"); }
    if (enabled("prepared-state")) { Fixture f; f.bind(); f.post.composed = true; f.graph.vk::RenderGraph::registerImage(f.names[1].namePostComposedTarget, f.post.intermediates[1].i, VK_IMAGE_ASPECT_COLOR_BIT, {VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_ASPECT_COLOR_BIT}); rejectPrepared(f, "prepared-state"); }
    if (enabled("prepared-extent")) { Fixture f; f.bind(); f.post.composed = true; ++f.post.intermediates[1].w; rejectPrepared(f, "prepared-extent"); }
    if (enabled("prepared-name")) { Fixture f; f.bind(); f.post.composed = true; f.names[1].namePostComposedTarget.clear(); rejectPrepared(f, "prepared-name"); }
    if (enabled("prepared-null-image")) { Fixture f; f.bind(); f.post.composed = true; f.post.intermediates[1].i = VK_NULL_HANDLE; rejectPrepared(f, "prepared-null-image"); }
    if (enabled("prepared-null-view")) { Fixture f; f.bind(); f.post.composed = true; f.post.intermediates[1].v = VK_NULL_HANDLE; rejectPrepared(f, "prepared-null-view"); }
    if (enabled("prepared-pair-name")) { Fixture f; f.bind(); f.post.composed = true; f.names[1].namePostComposedTarget = f.names[0].namePostComposedTarget; rejectPrepared(f, "prepared-pair-name"); }
    if (enabled("prepared-pair-image")) { Fixture f; f.bind(); f.post.composed = true; f.post.intermediates[1].i = f.post.intermediates[0].i; rejectPrepared(f, "prepared-pair-image"); }
    if (enabled("prepared-pair-view")) { Fixture f; f.bind(); f.post.composed = true; f.post.intermediates[1].v = f.post.intermediates[0].v; rejectPrepared(f, "prepared-pair-view"); }
    if (enabled("prepared-output-name")) { Fixture f; f.bind(); f.post.composed = true; f.names[1].namePostComposedTarget = f.names[0].nameTarget; rejectPrepared(f, "prepared-output-name"); }
    if (enabled("prepared-output-image")) { Fixture f; f.bind(); f.post.composed = true; f.post.intermediates[1].i = f.views[0].targetImage; rejectPrepared(f, "prepared-output-image"); }
    if (enabled("prepared-output-view")) { Fixture f; f.bind(); f.post.composed = true; f.post.intermediates[1].v = f.views[0].targetImageView; rejectPrepared(f, "prepared-output-view"); }
    if (enabled("prepared-exposure-value")) { Fixture f; f.bind(); f.post.composed = true; f.names[1].namePostComposedTarget = kExposureValue; rejectPrepared(f, "prepared-exposure-value"); }
    if (enabled("prepared-exposure-history")) { Fixture f; f.bind(); f.post.composed = true; f.enableExposure(false); f.names[1].namePostComposedTarget = kExposureHistory; rejectPrepared(f, "prepared-exposure-history"); }
    if (enabled("prepared-exposure-histogram")) { Fixture f; f.bind(); f.post.composed = true; f.enableExposure(); f.names[1].namePostComposedTarget = kExposureHistogram; rejectPrepared(f, "prepared-exposure-histogram"); }
    if (enabled("generation")) { Fixture f; f.bind(); f.views[1].targetGeneration++; rejectBeforeSideEffects(f, "generation"); }
    if (enabled("hdr-descriptor")) { Fixture f; f.bind(); f.post.colorViews[1] = fake<VkImageView>(999); rejectBeforeSideEffects(f, "hdr-descriptor"); }
    if (enabled("hdr-sampler")) { Fixture f; f.bind(); f.post.colorSamplers[1] = fake<VkSampler>(51); rejectBeforeSideEffects(f, "hdr-sampler"); }
    if (enabled("taa-descriptor")) { Fixture f; f.bind(); f.taa.bypass[1] = false; rejectBeforeSideEffects(f, "taa-descriptor"); }
    if (enabled("color-image")) { Fixture f; f.hdr.colors[1].image = VK_NULL_HANDLE; bool threw = false; try { (void)f.pipeline.resolveCompositionInputs({0,1}, f.views[1]); } catch (const std::exception&) { threw = true; } check(threw, "color-image: expected rejection"); }
    if (enabled("depth-image")) { Fixture f; f.bind(); f.views[1].sceneTargets.postReadsDepth = true; f.views[1].sceneTargets.depth.image = fake<VkImage>(999); rejectBeforeSideEffects(f, "depth-image"); }
    if (enabled("depth-view")) { Fixture f; f.bind(); f.views[1].sceneTargets.postReadsDepth = true; f.views[1].sceneTargets.depth.view = fake<VkImageView>(999); rejectBeforeSideEffects(f, "depth-view"); }
    if (enabled("depth-sampler")) { Fixture f; f.bind(); f.views[1].sceneTargets.postReadsDepth = true; f.hdr.depthSamplerHandle = VK_NULL_HANDLE; rejectBeforeSideEffects(f, "depth-sampler"); }
    if (enabled("depth-samples")) { Fixture f; f.bind(); f.views[1].sceneTargets.postReadsDepth = true; f.hdr.cfg.samples = VK_SAMPLE_COUNT_4_BIT; rejectBeforeSideEffects(f, "depth-samples"); }
    if (enabled("missing-depth-view")) { Fixture f; f.bind(); f.views[1].sceneTargets.postReadsDepth = true; f.views[1].sceneTargets.depth.view = VK_NULL_HANDLE; f.hdr.depths[1].view = VK_NULL_HANDLE; rejectBeforeSideEffects(f, "missing-depth-view"); }
    if (enabled("missing-depth")) { Fixture f; f.bind(); f.views[1].sceneTargets.postReadsDepth = true; f.views[1].sceneTargets.depth.image = VK_NULL_HANDLE; f.hdr.depths[1].image = VK_NULL_HANDLE; rejectBeforeSideEffects(f, "missing-depth"); }
    if (enabled("selected-color")) { Fixture f; f.bind(); f.selectTaa(1); f.names[1].nameTAA = f.names[0].nameTAA; rejectBeforeSideEffects(f, "selected-color"); }
    if (enabled("hdr-graph")) { Fixture f; f.bind(); f.names[1].nameHDRTarget = f.names[0].nameHDRTarget; rejectBeforeSideEffects(f, "hdr-graph"); }
    if (enabled("color-aspect")) { Fixture f; f.bind(); f.graph.reset(); f.graph.vk::RenderGraph::registerImage(f.names[0].nameHDRTarget, f.hdr.colors[0].image); f.graph.vk::RenderGraph::registerImage(f.names[1].nameHDRTarget, f.hdr.colors[1].image, VK_IMAGE_ASPECT_DEPTH_BIT); rejectBeforeSideEffects(f, "color-aspect"); }
    if (enabled("depth-graph")) { Fixture f; f.bind(); f.views[1].sceneTargets.postReadsDepth = true; f.names[1].nameDepth = f.names[0].nameDepth; rejectBeforeSideEffects(f, "depth-graph"); }
    if (enabled("fog-image")) { Fixture f; f.bind(); auto id = f.graph.vk::RenderGraph::registerImage(f.names[1].nameVolumetricFogAccum, fake<VkImage>(300)); f.views[1].fogVolume = {id, fake<VkImage>(301), fake<VkImageView>(302), fake<VkSampler>(303)}; rejectBeforeSideEffects(f, "fog-image"); }
    if (enabled("fog-id")) { Fixture f; f.bind(); auto id = f.graph.vk::RenderGraph::registerImage(f.names[1].nameVolumetricFogAccum, fake<VkImage>(300)); f.views[1].fogVolume = {id + 1, fake<VkImage>(300), fake<VkImageView>(302), fake<VkSampler>(303)}; rejectBeforeSideEffects(f, "fog-id"); }
    if (enabled("exposure-hdr")) { Fixture f; f.bind(); f.selectTaa(1); f.enableExposure(); f.names[1].nameHDRTarget = f.names[0].nameHDRTarget; rejectBeforeSideEffects(f, "exposure-hdr"); }
    if (enabled("bloom-missing")) { Fixture f; f.bind(); f.enableBloom(); f.bindBloom(0,f.bloom.outputs[0]); rejectBeforeSideEffects(f, "bloom-missing"); }
    if (enabled("bloom-name")) { Fixture f; f.bind(); f.enableBloom(); f.bindBloom(); f.names[1].nameBloomTarget = f.names[0].nameBloomTarget; rejectBeforeSideEffects(f, "bloom-name"); }
    if (enabled("bloom-image")) { Fixture f; f.bind(); f.enableBloom(); f.bindBloom(0,f.bloom.outputs[0]); f.bindBloom(1,fake<VkImage>(450)); rejectBeforeSideEffects(f, "bloom-image"); }
    if (enabled("bloom-aspect")) { Fixture f; f.bind(); f.enableBloom(); f.bindBloom(0,f.bloom.outputs[0]); f.bindBloom(1,f.bloom.outputs[1],VK_IMAGE_ASPECT_DEPTH_BIT); rejectBeforeSideEffects(f, "bloom-aspect"); }
    if (enabled("bloom-kind")) { Fixture f; f.bind(); f.enableBloom(); f.bindBloom(0,f.bloom.outputs[0]); f.graph.registerBuffer(f.names[1].nameBloomTarget,fake<VkBuffer>(450)); rejectBeforeSideEffects(f, "bloom-kind"); }
    if (enabled("bloom-stale")) { Fixture f; f.bind(); f.enableBloom(); f.bindBloom(); f.graph.reset(); f.bind(); f.bindBloom(0,f.bloom.outputs[0]); rejectBeforeSideEffects(f, "bloom-stale"); }
    if (enabled("bloom-source")) { Fixture f; f.bind(); f.selectTaa(1); f.enableBloom(); f.bindBloom(); f.bloom.sources[1]=f.hdr.colors[1].view; rejectBeforeSideEffects(f, "bloom-source"); }
    if (enabled("bloom-extent")) { Fixture f; f.bind(); f.enableBloom(); f.bindBloom(); ++f.bloom.extents[1].width; rejectBeforeSideEffects(f, "bloom-extent"); }
    if (enabled("bloom-owner")) { Fixture f; f.bind(); f.pipeline.m_ownership.bloomPass=true; rejectBeforeSideEffects(f, "bloom-owner"); }
    if (enabled("normal-name")) { Fixture f; f.bind(); f.setupNormals(); f.names[1].nameNormal=f.names[0].nameNormal; rejectBeforeSideEffects(f, "normal-name"); }
    if (enabled("normal-missing")) { Fixture f; f.bind(); f.setupNormals(true,false); rejectBeforeSideEffects(f, "normal-missing"); }
    if (enabled("normal-image")) { Fixture f; f.bind(); f.setupNormals(true,false); f.graph.vk::RenderGraph::registerImage(f.names[1].nameNormal,fake<VkImage>(750)); rejectBeforeSideEffects(f, "normal-image"); }
    if (enabled("normal-aspect")) { Fixture f; f.bind(); f.setupNormals(true,false); f.graph.vk::RenderGraph::registerImage(f.names[1].nameNormal,f.hdr.normalTarget(0,1).image,VK_IMAGE_ASPECT_DEPTH_BIT); rejectBeforeSideEffects(f, "normal-aspect"); }
    if (enabled("normal-kind")) { Fixture f; f.bind(); f.setupNormals(true,false); f.graph.registerBuffer(f.names[1].nameNormal,fake<VkBuffer>(750)); rejectBeforeSideEffects(f, "normal-kind"); }
    if (enabled("normal-stale")) { Fixture f; f.bind(); f.setupNormals(); f.graph.reset(); f.bind(); f.setupNormals(true,false); rejectBeforeSideEffects(f, "normal-stale"); }
    if (enabled("normal-native-image")) { Fixture f; f.bind(); f.setupNormals(); f.hdr.normals[1].image=VK_NULL_HANDLE; rejectBeforeSideEffects(f, "normal-native-image"); }
    if (enabled("normal-native-view")) { Fixture f; f.bind(); f.setupNormals(); f.hdr.normals[1].view=VK_NULL_HANDLE; rejectBeforeSideEffects(f, "normal-native-view"); }
    if (enabled("normal-snapshot-image")) { Fixture f; f.bind(); f.setupNormals(); f.views[1].sceneTargets.normal.image=fake<VkImage>(750); rejectBeforeSideEffects(f, "normal-snapshot-image"); }
    if (enabled("normal-snapshot-view")) { Fixture f; f.bind(); f.setupNormals(); f.views[1].sceneTargets.normal.view=fake<VkImageView>(750); rejectBeforeSideEffects(f, "normal-snapshot-view"); }
    if (enabled("normal-sampler")) { Fixture f; f.bind(); f.setupNormals(); f.hdr.normalSamplerHandle=VK_NULL_HANDLE; rejectBeforeSideEffects(f, "normal-sampler"); }
    if (enabled("normal-descriptor-view")) { Fixture f; f.bind(); f.setupNormals(); f.post.normalViews[1]=fake<VkImageView>(750); rejectBeforeSideEffects(f, "normal-descriptor-view"); }
    if (enabled("normal-descriptor-sampler")) { Fixture f; f.bind(); f.setupNormals(); f.post.normalSamplers[1]=fake<VkSampler>(750); rejectBeforeSideEffects(f, "normal-descriptor-sampler"); }
    if (enabled("normal-ownership")) { Fixture f; f.bind(); f.setupNormals(); f.pipeline.m_config.attachments.normalGBuffer=false; rejectBeforeSideEffects(f, "normal-ownership"); }
    if (enabled("normal-samples")) { Fixture f; f.bind(); f.setupNormals(); f.hdr.cfg.samples=VK_SAMPLE_COUNT_4_BIT; rejectBeforeSideEffects(f, "normal-samples"); }
    if (enabled("target-preflight")) { Fixture f; f.bind(); f.graph.vk::RenderGraph::registerImage("occupied", f.views[1].targetImage); rejectBeforeSideEffects(f, "target-preflight"); }
    if (enabled("target-name")) { Fixture f; f.bind(); f.names[1].nameTarget = f.names[0].nameTarget; rejectBeforeSideEffects(f, "target-name"); }
    if (enabled("target-image")) { Fixture f; f.bind(); f.views[1].targetImage = f.views[0].targetImage; rejectBeforeSideEffects(f, "target-image"); }
    if (enabled("target-view-alias")) { Fixture f; f.bind(); f.enableExposure(); f.views[1].targetImageView = f.views[0].targetImageView; rejectBeforeSideEffects(f, "target-view-alias"); }
    if (enabled("target-xr")) { Fixture f; f.bind(); f.views[1].useXR = true; rejectBeforeSideEffects(f, "target-xr"); }
    if (enabled("target-buffer")) { Fixture f; f.bind(); f.graph.registerBuffer(f.names[1].nameTarget, fake<VkBuffer>(600)); rejectBeforeSideEffects(f, "target-buffer"); }
    if (enabled("target-other-image")) { Fixture f; f.bind(); f.graph.vk::RenderGraph::registerImage(f.names[1].nameTarget, fake<VkImage>(601)); rejectBeforeSideEffects(f, "target-other-image"); }
    if (enabled("target-aspect")) { Fixture f; f.bind(); f.graph.vk::RenderGraph::registerImage(f.names[1].nameTarget, f.views[1].targetImage, VK_IMAGE_ASPECT_DEPTH_BIT); rejectBeforeSideEffects(f, "target-aspect"); }
    if (enabled("target-entry")) { Fixture f; f.bind(); f.graph.vk::RenderGraph::registerImage(f.names[1].nameTarget, f.views[1].targetImage, VK_IMAGE_ASPECT_COLOR_BIT, {VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_ASPECT_COLOR_BIT}); rejectBeforeSideEffects(f, "target-entry"); }
    if (enabled("stale")) { Fixture f; f.bind(); f.graph.reset(); f.graph.vk::RenderGraph::registerImage(f.names[0].nameHDRTarget, f.hdr.colors[0].image); rejectBeforeSideEffects(f, "stale"); }
}
int main(int argc, char** argv) try {
    const std::string_view selection = argc > 1 ? argv[1] : "";
    negativeCases(selection);
    familySnapshotCases(selection);
    if (!selection.empty()) return 0;
    {
        Fixture f; f.bind(); f.hdr.cfg.samples = VK_SAMPLE_COUNT_4_BIT; f.hdr.depths[0] = {}; f.hdr.depthSamplerHandle = VK_NULL_HANDLE;
        const auto hdr = f.pipeline.resolveCompositionInputs({0, 0}, f.views[0]);
        check(hdr.color.image == fake<VkImage>(10) && hdr.color.view == fake<VkImageView>(11) && hdr.depthImage == VK_NULL_HANDLE && hdr.depthView == fake<VkImageView>(71) && hdr.depthSampler == fake<VkSampler>(72), "HDR / black fallback");
        f.run(); check(f.post.begin == 1 && f.post.writes == 2 && f.pipeline.exposureDeclarations == 1 && f.post.descriptorWrites == 4 && f.graph.targets == 2, "valid stereo");
    }
    {
        Fixture f; f.bind(); f.selectTaa(1); f.views[1].sceneTargets.postReadsDepth = true;
        auto selected = f.pipeline.resolveCompositionInputs({0, 1}, f.views[1]);
        check(selected.color.image == fake<VkImage>(102) && selected.color.view == fake<VkImageView>(103) && selected.depthImage == fake<VkImage>(40) && selected.depthView == fake<VkImageView>(41) && selected.depthSampler == fake<VkSampler>(60), "TAA / sampled depth");
        f.run(); check(f.post.writes == 2 && f.post.depthViews[1] == fake<VkImageView>(41) && f.post.depthSamplers[1] == fake<VkSampler>(60), "valid TAA depth family");
    }
    {
        Fixture f; f.bind(); f.views[1].targetGeneration++; bool threw = false;
        try { f.pipeline.prepareCompositionFamily(f.frame, f.views); } catch (const std::exception&) { threw = true; }
        check(threw && f.post.begin == 0 && f.post.writes == 0 && f.post.preparedSnapshot == 123 &&
              f.post.ready[0] && f.post.ready[1] && f.post.ready[2] && f.post.ready[3], "standalone preparation preflight");
    }
    for (unsigned mode : {0u, 1u, 2u}) {
        Fixture f; f.bind(); f.post.composed = true;
        if (mode == 2) { f.names[1].nameTarget = f.names[0].nameTarget; f.views[1].targetImage = f.views[0].targetImage; }
        const unsigned count = mode == 0 ? 1 : 2;
        f.run(count);
        check(f.graph.targets == (mode == 1 ? 2u : 1u), "composed output count");
        for (unsigned i = 0; i < count; ++i) {
            const auto id = f.graph.getResourceId(f.names[i].namePostComposedTarget);
            check(vk::RenderGraphDependencyTestAccess::readsColor(f.graph, f.names[i].namePostProcess, id),
                  "composed resolve reads private image");
        }
    }
    for (bool histogram : {false, true}) {
        Fixture f; f.bind(); f.post.composed = true;
        if (histogram) f.enableExposure(false);
        f.names[1].namePostComposedTarget = histogram ? kExposureHistogram : kExposureHistory;
        f.run();
        check(f.graph.targets == 2, "unused exposure name remains available");
    }
    {
        Fixture f; f.bind(); f.names[1].namePostComposedTarget = kExposureValue;
        f.run(); check(f.graph.targets == 2, "AA-off ignores intermediate name");
    }
    {
        Fixture f; f.bind(); f.enableExposure();
        const auto buffers = f.pipeline.exposureGraphBuffers(f.frame.frameIndex);
        for (std::size_t i = 0; i < buffers.size(); ++i)
            f.graph.registerBuffer(kExposureBufferNames[i], buffers[i], kExposureBufferEntries[i]);
        f.run();
        check(f.post.writes == 2 && f.pipeline.exposureDeclarations == 1 && f.graph.targets == 2,
              "matching exposure buffers remain reusable");
    }
    {
        Fixture f; f.bind(); f.enableExposure(false);
        f.names[1].nameTarget = kExposureHistogram;
        f.run(); check(f.graph.targets == 2, "inactive exposure name remains available as output");
    }
    for (bool composed : {false, true}) {
        Fixture f; f.bind(); f.post.composed = composed; f.pipeline.m_targetGeneration = 8;
        const auto before = vk::RenderGraphDependencyTestAccess::snapshot(f.graph);
        bool rejected = false;
        try { f.pipeline.validatePreparedCompositionGraphFamily(f.graph, f.frame, f.views); }
        catch (const std::exception&) { rejected = true; }
        check(rejected && f.post.ready[0] && f.post.ready[1] &&
              vk::RenderGraphDependencyTestAccess::snapshot(f.graph) == before,
              "prepared stale generation with matching snapshot");
    }
    {
        Fixture f; f.bind(); f.post.composed = true;
        f.graph.registerBuffer(f.names[1].namePostComposedTarget, fake<VkBuffer>(900));
        const auto before = vk::RenderGraphDependencyTestAccess::snapshot(f.graph);
        bool rejected = false;
        try { f.pipeline.registerComposition(f.graph, f.frame, f.views[1], false, nullptr); }
        catch (const std::exception&) { rejected = true; }
        check(rejected && f.post.descriptorWrites == 0 &&
              vk::RenderGraphDependencyTestAccess::snapshot(f.graph) == before,
              "standalone intermediate refusal before descriptors");
    }
    for (bool temporal : {false, true}) for (unsigned count : {1u, 2u}) for (unsigned slot : {0u, 1u}) {
        Fixture f; f.frame.frameIndex=slot; f.bind(); if (temporal) { f.selectTaa(0); f.selectTaa(1); }
        f.enableBloom(); f.bindBloom(); f.run(count);
        check(f.post.writes == count && f.bloom.checks == count * 2, "valid bloom family");
    }
    for (bool temporal : {false, true}) for (unsigned count : {1u, 2u}) for (unsigned slot : {0u, 1u}) {
        Fixture f; f.frame.frameIndex=slot; f.bind(); if (temporal) { f.selectTaa(0); f.selectTaa(1); }
        f.setupNormals(); f.run(count);
        check(f.post.writes == count, "valid normal family");
        for (unsigned i = 0; i < count; ++i)
            check(vk::RenderGraphDependencyTestAccess::readsColor(f.graph, f.names[i].namePostProcess,
                  f.graph.getResourceId(f.names[i].nameNormal)), "post graph must read admitted normal");
    }
    {
        Fixture f; f.bind(); f.setupNormals(); f.names[1].nameNormal=f.names[0].nameNormal;
        const auto before = vk::RenderGraphDependencyTestAccess::snapshot(f.graph);
        bool rejected = false;
        try { f.pipeline.registerComposition(f.graph, f.frame, f.views[1], true, nullptr); }
        catch (const std::exception&) { rejected = true; }
        check(rejected && f.post.descriptorWrites == 0 && vk::RenderGraphDependencyTestAccess::snapshot(f.graph) == before,
              "standalone composition normal identity");
    }
    {
        Fixture f; f.bind(); f.pipeline.m_config.attachments.normalGBuffer=true;
        f.hdr.normalSamplerHandle=VK_NULL_HANDLE; f.run();
        check(f.post.writes == 2, "undemanded normals impose no graph or descriptor requirement");
    }
    { Fixture f; f.bind(); f.pipeline.m_bloomPass=&f.bloom; f.run(); check(f.bloom.checks==0 && f.post.writes==2, "disabled bloom requires no graph binding"); }
    {
        Fixture f; f.bind(); f.selectTaa(1); f.enableBloom(); f.bindBloom();
        f.names[1].nameBloomTarget = f.names[0].nameBloomTarget;
        const auto before = vk::RenderGraphDependencyTestAccess::snapshot(f.graph);
        bool rejected = false;
        try { f.pipeline.registerComposition(f.graph, f.frame, f.views[1], false, nullptr); }
        catch (const std::exception&) { rejected = true; }
        check(rejected && f.post.descriptorWrites == 0 && vk::RenderGraphDependencyTestAccess::snapshot(f.graph) == before,
              "standalone composition bloom identity");
    }
    { Fixture f; f.bind(); f.run(1); check(f.post.writes == 1 && f.graph.targets == 1, "valid mono"); }
    for (bool sameView : {false, true}) {
        Fixture f; f.bind(); f.names[1].nameTarget = f.names[0].nameTarget; f.views[1].targetImage = f.views[0].targetImage;
        if (sameView) f.views[1].targetImageView = f.views[0].targetImageView;
        f.run(); check(f.post.writes == 2 && f.graph.targets == 1, "shared SBS target with same or distinct views");
    }
    { Fixture f; f.bind(); f.selectTaa(1); f.names[1].nameHDRTarget = f.names[0].nameHDRTarget; f.run(); check(f.post.writes == 2, "disabled exposure does not require HDR"); }
    {
        Fixture f; f.bind(); f.selectTaa(1); f.enableExposure();
        const auto id = f.graph.vk::RenderGraph::registerImage(f.names[1].nameVolumetricFogAccum, fake<VkImage>(300));
        f.views[1].fogVolume = {id, fake<VkImage>(300), fake<VkImageView>(301), fake<VkSampler>(302)};
        f.run(); check(f.post.writes == 2 && f.post.descriptorWrites == 4, "valid TAA, exposure HDR and fog family");
    }
    {
        Fixture f; TestGraph dynamic(nullptr); f.bind(dynamic);
        const vk::ResourceState producer{VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_ASPECT_COLOR_BIT};
        const vk::ResourceState requested{VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, VK_IMAGE_ASPECT_COLOR_BIT};
        const auto id = dynamic.vk::RenderGraph::registerImage(f.names[1].nameTarget, f.views[1].targetImage, VK_IMAGE_ASPECT_COLOR_BIT, producer);
        const auto before = vk::RenderGraphDependencyTestAccess::snapshot(dynamic);
        check(dynamic.validateImageRegistration(f.names[1].nameTarget, f.views[1].targetImage, VK_IMAGE_ASPECT_COLOR_BIT, requested) == id && vk::RenderGraphDependencyTestAccess::snapshot(dynamic) == before, "dynamic query preserves producer");
        FrameOrchestrator coordinator{{PresentationPath::HdrComposite, &f.pipeline, nullptr}, &dynamic};
        coordinator.recordPresentationPasses(f.frame, f.views, {});
        check(f.post.writes == 2 && dynamic.targets == 2, "dynamic coordinator accepts matching target with differing entry state");
    }
    std::cout << "composition admission host fixture passed\n";
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
