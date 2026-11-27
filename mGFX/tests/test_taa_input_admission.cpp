// Production view-pass declarations with real RenderGraph and native-owner doubles.
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/TemporalDepthHistory.h"
#include "vk/RenderGraph.h"
#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vector>

template<class T> T handle(std::uintptr_t n) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>(n);
    else return static_cast<T>(n);
}
namespace mgfx {
namespace vk {
struct FrameContext { std::uint32_t frameIndex = 0; };
struct RenderGraphDependencyTestAccess {
    using State = std::tuple<VkImageLayout, VkPipelineStageFlags2, VkAccessFlags2, VkImageAspectFlags>;
    using Resource = std::tuple<std::string, ResourceType, VkImage, VkBuffer, VkImageAspectFlags, State, State, std::uint64_t>;
    struct Snapshot {
        std::vector<Resource> resources;
        std::size_t passes; std::uint32_t markers;
        std::array<std::size_t, RenderGraph::kMaxStageBoundaries> boundaries;
        bool operator==(const Snapshot&) const = default;
    };
    static State state(const ResourceState& s) { return {s.layout, s.stageMask, s.accessMask, s.aspectMask}; }
    static Snapshot snapshot(const RenderGraph& g) {
        Snapshot result{{}, g.m_passCount, g.m_stageBoundaryMask, g.m_stagePassBoundaries};
        for (const auto& r : g.m_resources) result.resources.emplace_back(r.name, r.type, r.image, r.buffer, r.imageAspectMask, state(r.initialState), state(r.currentState), r.registrationEpoch);
        return result;
    }
    static const RenderPassDef& pass(const RenderGraph& g, std::string_view name) {
        for (std::size_t i = 0; i < g.m_passCount; ++i) if (g.m_passes[i].name == name) return g.m_passes[i];
        throw std::runtime_error("expected graph pass missing");
    }
};
}
struct FrameViewNames {
    std::string nameHDRTarget = "hdr", nameVelocity = "velocity", nameDepth = "depth",
        nameExpectedPreviousDepth = "expected-depth", nameTAATarget = "taa-target", nameTAA = "taa-pass",
        nameBloomTarget = "bloom-target", nameBloom = "bloom-pass";
    std::array<std::string, 2> nameTAAHistory{"history0", "history1"};
    std::array<std::string, 2> nameTAADepthHistory{"depth-history0", "depth-history1"};
};
struct FrameViewContext {
    const FrameViewNames* names = nullptr;
    std::uint32_t resourceViewSlot = 1; std::uint64_t renderSequence = 2, targetGeneration = 7;
    struct Temporal { bool resolve = true, reproject = true; bool allowsResolve() const { return resolve; } bool allowsReprojection() const { return reproject; } } temporalHistory;
    bool temporalHistoryValid = true;
    struct { VkExtent2D extent{64, 48}; } sceneTargets;
};
struct HDRPass {
    struct Target { VkImage image = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; VkExtent2D extent{64,48}; };
    std::array<Target,4> hdr{}, velocity{}, depth{}, expected{};
    struct Config { VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT; TemporalDepthHistoryMode temporalDepthHistoryMode = TemporalDepthHistoryMode::Disabled; } cfg;
    VkExtent2D globalExtent{64,48}; std::array<VkExtent2D,2> extents{{{64,48},{64,48}}};
    HDRPass() {
        for (std::size_t i=0; i<4; ++i) {
            const auto n = 100 + i * 20;
            hdr[i] = {handle<VkImage>(n), handle<VkImageView>(n+1), {64,48}};
            velocity[i] = {handle<VkImage>(n+2), handle<VkImageView>(n+3), {64,48}};
            depth[i] = {handle<VkImage>(n+4), handle<VkImageView>(n+5), {64,48}};
            expected[i] = {handle<VkImage>(n+6), handle<VkImageView>(n+7), {64,48}};
        }
    }
    const auto& hdrTargets() const { return hdr; } const auto& velocityTargets() const { return velocity; }
    const auto& depthTargets() const { return depth; } const auto& expectedPreviousDepthTargets() const { return expected; }
    const Target& hdrTarget(unsigned frame, unsigned view) const { return hdr.at(PresentationResourceKey{frame,view}.index(2)); }
    VkExtent2D extent() const { return globalExtent; } VkExtent2D extent(unsigned view) const { return extents.at(view); }
    const Config& config() const { return cfg; } VkSampler hdrSampler() const { return handle<VkSampler>(999); }
};
struct TAAPass {
    struct Shape { std::array<VkExtent2D,2> extents{{{64,48},{64,48}}}; VkExtent2D storageExtent(unsigned v) const { return extents.at(v); } } shape;
    struct PreparedView { VkImage priorHistory, currentHistory; bool useHistory, currentInitialized; VkImage priorDepthHistory, currentDepthHistory; };
    struct Inputs { unsigned frame=0, view=0; std::uint64_t sequence=0, generation=0; bool viewValid=false, reusable=false; VkImageView hdr=VK_NULL_HANDLE, velocity=VK_NULL_HANDLE, depth=VK_NULL_HANDLE, expected=VK_NULL_HANDLE; } captured;
    TemporalDepthHistoryMode mode = TemporalDepthHistoryMode::Disabled;
    bool bypassed=false, warm=false; unsigned prepareCount=0, bypassCount=0;
    TemporalDepthHistoryMode depthHistoryMode() const { return mode; } const Shape& targetShape() const { return shape; }
    bool isBypassed(unsigned, unsigned) const { return bypassed; }
    void stageBypass(unsigned, unsigned, std::uint64_t, std::uint64_t) { bypassed=true; ++bypassCount; }
    VkImage resolvedImage(unsigned f, unsigned v) const { return handle<VkImage>(400 + f*10+v); }
    VkImageView resolvedTarget(unsigned f, unsigned v) const { return handle<VkImageView>(500 + f*10+v); }
    PreparedView prepareView(unsigned f,unsigned v,std::uint64_t seq,std::uint64_t gen,bool valid,bool reuse,VkImageView h,VkImageView vel,VkImageView d,VkImageView exp) {
        ++prepareCount; captured = {f,v,seq,gen,valid,reuse,h,vel,d,exp};
        return {handle<VkImage>(600),handle<VkImage>(601),warm,warm,handle<VkImage>(602),handle<VkImage>(603)};
    }
    void recordDispatch(VkCommandBuffer, unsigned, unsigned) {}
};
struct PostPass {
    unsigned writes=0, frame=0, view=0; VkImageView source=VK_NULL_HANDLE; VkSampler sampler=VK_NULL_HANDLE;
    void updateHdrDescriptor(unsigned f,unsigned v,VkImageView s,VkSampler sampler_) { ++writes; frame=f; view=v; source=s; sampler=sampler_; }
};
struct BloomPass {
    struct Output { VkImage image; };
    unsigned binds=0, prepares=0; std::size_t slot=0; VkImageView source=VK_NULL_HANDLE; VkExtent2D extent{};
    void bindSourceDescriptor(std::size_t i,VkImageView s) { ++binds; slot=i; source=s; }
    Output prepareView(unsigned,unsigned,VkImageView s,VkExtent2D e) { ++prepares; source=s; extent=e; return {handle<VkImage>(800)}; }
    void render(VkCommandBuffer,unsigned,unsigned) {}
};
struct PostProcessPipeline {
#include "taa_color_source.inc"
    struct Config { unsigned framesInFlight=2, viewCapacity=2; } m_config;
    struct Ownership { bool taaPass=true, bloomPass=false; } m_ownership;
    HDRPass* m_hdrPass; TAAPass* m_taaPass; PostPass* m_postProcessPass; BloomPass* m_bloomPass;
    bool m_initialized=true; std::uint64_t m_targetGeneration=7;
    ColorSource resolveColorSource(std::uint32_t,std::uint32_t) const;
    std::size_t validateViewKey(PresentationResourceKey) const;
    void registerViewPasses(vk::RenderGraph&, const vk::FrameContext&, const FrameViewContext&);
};
#include "taa_input_bodies.inc"
}
using namespace mgfx;
void check(bool value, const std::string& msg) { if (!value) throw std::runtime_error(msg); }
enum class Fault { None, Missing, Stale, Kind, Image, Aspect };
struct Fixture {
    HDRPass hdr; TAAPass taa; PostPass post; BloomPass bloom;
    PostProcessPipeline pipeline{{2,2},{true,false},&hdr,&taa,&post,&bloom};
    vk::RenderGraph graph{vk::RenderGraphCapacity{}}; vk::FrameContext frame{1};
    FrameViewNames names; FrameViewContext view{&names};
    std::size_t index() const { return PresentationResourceKey{frame.frameIndex,view.resourceViewSlot}.index(2); }
    void mode(TemporalDepthHistoryMode m) { hdr.cfg.temporalDepthHistoryMode=m; taa.mode=m; }
    void bind(std::string_view bad = {}, Fault fault = Fault::None) {
        struct Binding { const std::string* name; HDRPass::Target* target; VkImageAspectFlags aspect; };
        const auto i=index();
        std::array<Binding,4> inputs{{{&names.nameHDRTarget,&hdr.hdr[i],VK_IMAGE_ASPECT_COLOR_BIT}, {&names.nameVelocity,&hdr.velocity[i],VK_IMAGE_ASPECT_COLOR_BIT}, {&names.nameDepth,&hdr.depth[i],VK_IMAGE_ASPECT_DEPTH_BIT}, {&names.nameExpectedPreviousDepth,&hdr.expected[i],VK_IMAGE_ASPECT_COLOR_BIT}}};
        if (fault==Fault::Stale) { graph.registerImage(bad, handle<VkImage>(900)); graph.reset(); }
        for (const auto& b:inputs) {
            const bool selected=*b.name==bad;
            if (selected && (fault==Fault::Missing || fault==Fault::Stale)) continue;
            if (selected && fault==Fault::Kind) { graph.registerBuffer(*b.name,handle<VkBuffer>(901)); continue; }
            graph.registerImage(*b.name, selected && fault==Fault::Image ? handle<VkImage>(902) : b.target->image,
                selected && fault==Fault::Aspect ? static_cast<VkImageAspectFlags>(b.aspect==VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_DEPTH_BIT) : b.aspect);
        }
        graph.addPass("existing-scene").build(); graph.markStageBoundary(0);
    }
    void run() { pipeline.registerViewPasses(graph, frame, view); }
};
void reject(Fixture& f, const std::string& label, unsigned bypass=0) {
    const auto before=vk::RenderGraphDependencyTestAccess::snapshot(f.graph);
    bool threw=false; try { f.run(); } catch(const std::exception&) { threw=true; }
    check(threw,label+": expected rejection");
    check(vk::RenderGraphDependencyTestAccess::snapshot(f.graph)==before && f.taa.prepareCount==0 && f.taa.bypassCount==bypass && f.post.writes==0 && f.bloom.binds==0 && f.bloom.prepares==0,label+": mutation before refusal");
}
void verifySuccess(TemporalDepthHistoryMode mode, bool warm, unsigned frame, unsigned view, bool reprojection=true, bool bloom=false) {
    Fixture f; f.frame.frameIndex=frame; f.view.resourceViewSlot=view; f.mode(mode); f.taa.warm=warm; f.view.temporalHistory.reproject=reprojection;
    f.pipeline.m_ownership.bloomPass=bloom; f.bind(); const auto i=f.index(); f.run();
    const auto& in=f.taa.captured;
    check(f.taa.prepareCount==1 && in.frame==frame && in.view==view && in.sequence==f.view.renderSequence && in.generation==7 && in.viewValid==reprojection && in.reusable && in.hdr==f.hdr.hdr[i].view && in.velocity==f.hdr.velocity[i].view && in.depth==f.hdr.depth[i].view && in.expected==(mode==TemporalDepthHistoryMode::SeparateExpectedDepth ? f.hdr.expected[i].view : VK_NULL_HANDLE), "prepared view identities");
    check(f.post.writes==1 && f.post.frame==frame && f.post.view==view && f.post.source==f.taa.resolvedTarget(frame,view) && f.post.sampler==f.hdr.hdrSampler(), "post source identity");
    const auto& pass=vk::RenderGraphDependencyTestAccess::pass(f.graph,f.names.nameTAA);
    const auto expectRead=[&](std::size_t at,std::string_view name,VkImageAspectFlags aspect) {
        check(at<pass.reads.size() && pass.reads[at].first==f.graph.getResourceId(name) && pass.reads[at].second.aspectMask==aspect, "TAA graph read identities");
    };
    expectRead(0,f.names.nameHDRTarget,VK_IMAGE_ASPECT_COLOR_BIT);
    expectRead(1,f.names.nameVelocity,VK_IMAGE_ASPECT_COLOR_BIT);
    expectRead(2,f.names.nameDepth,VK_IMAGE_ASPECT_DEPTH_BIT);
    std::size_t next=3;
    if(warm) { expectRead(next++,f.names.nameTAAHistory[0],VK_IMAGE_ASPECT_COLOR_BIT); if(mode!=TemporalDepthHistoryMode::Disabled) expectRead(next++,f.names.nameTAADepthHistory[0],VK_IMAGE_ASPECT_COLOR_BIT); }
    if(mode==TemporalDepthHistoryMode::SeparateExpectedDepth) expectRead(next++,f.names.nameExpectedPreviousDepth,VK_IMAGE_ASPECT_COLOR_BIT);
    check(pass.reads.size()==next,"TAA graph read count");
    check(pass.writes.size()==(mode==TemporalDepthHistoryMode::Disabled ? 2u : 3u),"TAA graph write count");
    if(bloom) {
        check(f.bloom.binds==1 && f.bloom.prepares==1 && f.bloom.slot==i && f.bloom.source==f.taa.resolvedTarget(frame,view) && f.bloom.extent.width==64 && f.bloom.extent.height==48,"bloom source identity");
        const auto& bp=vk::RenderGraphDependencyTestAccess::pass(f.graph,f.names.nameBloom);
        check(bp.reads.size()==1 && bp.reads[0].first==f.graph.getResourceId(f.names.nameTAATarget),"bloom graph source");
    }
}
void graphFailures(std::string_view select) {
    const std::array<std::pair<std::string_view,Fault>,5> faults{{{"missing",Fault::Missing},{"stale",Fault::Stale},{"kind",Fault::Kind},{"image",Fault::Image},{"aspect",Fault::Aspect}}};
    const std::array<std::string_view,4> inputs{"hdr","velocity","depth","expected-depth"};
    for(auto input:inputs) for(auto [name,fault]:faults) {
        const std::string label="binding-"+std::string(input)+"-"+std::string(name);
        if(!select.empty() && select!=label) continue;
        Fixture f; f.mode(TemporalDepthHistoryMode::SeparateExpectedDepth); f.bind(input,fault); reject(f,label);
    }
}
void nativeFailures(std::string_view select) {
    const auto enabled=[&](std::string_view s){return select.empty() || select==s;};
    if(enabled("generation")) { Fixture f; f.bind(); ++f.view.targetGeneration; reject(f,"generation"); }
    if(enabled("scene-extent")) { Fixture f; f.bind(); ++f.view.sceneTargets.extent.width; reject(f,"scene-extent"); }
    if(enabled("committed-extent")) { Fixture f; f.bind(); ++f.hdr.extents[1].width; reject(f,"committed-extent"); }
    if(enabled("taa-extent")) { Fixture f; f.bind(); ++f.taa.shape.extents[1].height; reject(f,"taa-extent"); }
    if(enabled("sample-count")) { Fixture f; f.bind(); f.hdr.cfg.samples=VK_SAMPLE_COUNT_4_BIT; reject(f,"sample-count"); }
    if(enabled("layout")) { Fixture f; f.bind(); f.taa.mode=TemporalDepthHistoryMode::PackedMotion; reject(f,"layout"); }
    const std::array<std::string_view,4> names{"hdr","velocity","depth","expected"};
    for(auto name:names) for(auto field:{"image","view","extent"}) {
        const std::string label="native-"+std::string(name)+"-"+field;
        if(!enabled(label)) continue;
        Fixture f; f.mode(TemporalDepthHistoryMode::SeparateExpectedDepth); f.bind(); auto i=f.index();
        auto* t=name=="hdr" ? &f.hdr.hdr[i] : name=="velocity" ? &f.hdr.velocity[i] : name=="depth" ? &f.hdr.depth[i] : &f.hdr.expected[i];
        if(std::string_view(field)=="image") t->image=VK_NULL_HANDLE;
        else if(std::string_view(field)=="view") t->view=VK_NULL_HANDLE;
        else ++t->extent.width;
        reject(f,label);
    }
    if(enabled("missing-owner")) { Fixture f; f.bind(); f.pipeline.m_taaPass=nullptr; reject(f,"missing-owner"); }
    if(enabled("uninitialized")) { Fixture f; f.bind(); f.pipeline.m_initialized=false; reject(f,"uninitialized"); }
    if(enabled("missing-hdr-owner")) { Fixture f; f.bind(); f.pipeline.m_hdrPass=nullptr; reject(f,"missing-hdr-owner"); }
    if(enabled("missing-post-owner")) { Fixture f; f.bind(); f.pipeline.m_postProcessPass=nullptr; reject(f,"missing-post-owner"); }
}
int main(int argc,char** argv) try {
    const std::string_view selection=argc>1 ? argv[1] : "";
    graphFailures(selection); nativeFailures(selection);
    if(selection.empty() || selection=="success") {
        for(auto mode:{TemporalDepthHistoryMode::Disabled,TemporalDepthHistoryMode::PackedMotion,TemporalDepthHistoryMode::SeparateExpectedDepth})
            for(bool warm:{false,true}) for(unsigned frame=0;frame<2;++frame) for(unsigned view=0;view<2;++view) verifySuccess(mode,warm,frame,view);
        verifySuccess(TemporalDepthHistoryMode::SeparateExpectedDepth,false,1,1,false,true);
    }
    if(selection.empty() || selection=="bypass-hdr") {
        Fixture f; f.view.temporalHistory.resolve=false; f.bind(f.names.nameHDRTarget,Fault::Image); reject(f,"bypass-hdr",1);
    }
    if(selection.empty()) {
        for(bool disabled:{false,true}) {
            Fixture f; f.pipeline.m_ownership.taaPass=!disabled; if(disabled) f.pipeline.m_taaPass=nullptr; f.view.temporalHistory.resolve=false;
            f.graph.registerImage(f.names.nameHDRTarget,f.hdr.hdr[f.index()].image); f.graph.addPass("existing-scene").build(); f.run();
            check(f.taa.prepareCount==0 && f.taa.bypassCount==(disabled ? 0u:1u) && f.post.source==f.hdr.hdr[f.index()].view,"bypass only requires HDR");
        }
        for(auto mode:{TemporalDepthHistoryMode::Disabled,TemporalDepthHistoryMode::PackedMotion}) {
            Fixture f; f.mode(mode); f.bind(f.names.nameExpectedPreviousDepth,Fault::Missing); f.run(); check(f.taa.prepareCount==1,"non-split ignores missing expected depth");
        }
    }
    std::cout << "TAA input admission host fixture passed\n"; return 0;
} catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
