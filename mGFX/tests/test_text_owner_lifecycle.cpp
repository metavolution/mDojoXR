// Full TextPass owner, with Vulkan/resource operations replaced by host sinks.
#include "TextPass.h"
#include "mgfx/vk/Image.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#define REQUIRE(x, message) do { if (!(x)) { std::fprintf(stderr, "%s (line %d): %s\n", message, __LINE__, #x); std::exit(1); } } while (false)
#define CHECK(x) REQUIRE(x, "fixture check failed")
namespace {
template<class T> T handle(std::uintptr_t n) { return reinterpret_cast<T>(n); }
std::uintptr_t nextHandle = 20;
enum class Failure { None, Set, Buffer, Pipeline, Font } failure = Failure::None;
int remaining = 0;
bool inject(Failure f) { return failure == f && remaining-- == 0; }
std::set<VkDescriptorSet> live, acquired, released;
std::vector<VkDescriptorSet> order, writes, binds;
std::map<VkDescriptorSet, VkImageView> images;
std::set<VkBuffer> buffers;
std::vector<std::vector<std::string>> pipelinePaths;
const mgfx::TextPass* preparingFontOwner = nullptr;
bool variedRecipe = false;
VkDescriptorSet sentinel = handle<VkDescriptorSet>(2);
VkDescriptorSetLayout layout = VK_NULL_HANDLE;
int resets = 0, attempts = 0, bufferAttempts = 0, pipelineAttempts = 0, layoutCreates = 0;
bool tearingDown = false;
void checkReleased() {
    REQUIRE(live == std::set<VkDescriptorSet>{sentinel}, "descriptor release before resource teardown");
}
void reset() {
    CHECK(live.empty() && buffers.empty() && layout == VK_NULL_HANDLE);
    live.insert(sentinel); acquired.clear(); released.clear(); order.clear(); writes.clear(); binds.clear(); images.clear();
    resets = attempts = bufferAttempts = pipelineAttempts = layoutCreates = 0;
    pipelinePaths.clear(); preparingFontOwner = nullptr;
    failure = Failure::None; tearingDown = false;
}
void finish(std::size_t count) {
    REQUIRE(acquired.size() == count && released == acquired, "descriptor exact-once release");
    REQUIRE(order.size() == count, "descriptor release count");
    checkReleased(); CHECK(resets == 0 && buffers.empty() && layout == VK_NULL_HANDLE);
    CHECK(live.erase(sentinel) == 1);
}
template<class F> void rejected(F f) { bool threw = false; try { f(); } catch (const std::exception&) { threw = true; } CHECK(threw); }
void uncommitted(const mgfx::TextPass& pass) {
    const auto report = pass.shaderArtifacts();
    REQUIRE(!pass.hasCommittedShaderArtifacts() && report.pipelineCount == 0 && report.paths.empty(),
            "artifacts remain uncommitted");
}
void committed(const mgfx::TextPass& pass, const std::vector<std::string>& expected) {
    const auto report = pass.shaderArtifacts();
    REQUIRE(pass.hasCommittedShaderArtifacts() && report.pipelineCount == 1,
            "one committed native pipeline slot");
    REQUIRE(report.paths == expected, "report paths match successful pipeline create-info");
}
}
extern "C" {
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout x, const VkAllocationCallbacks*) {
    checkReleased(); CHECK(layout == x); layout = VK_NULL_HANDLE;
}
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, std::uint32_t n, const VkWriteDescriptorSet* w, std::uint32_t, const VkCopyDescriptorSet*) {
    CHECK(n == 1 && live.contains(w->dstSet) && w->dstSet != sentinel && w->pImageInfo);
    writes.push_back(w->dstSet); images[w->dstSet] = w->pImageInfo->imageView;
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, std::uint32_t, std::uint32_t n, const VkDescriptorSet* sets, std::uint32_t, const std::uint32_t*) {
    CHECK(n == 1 && live.contains(*sets)); binds.push_back(*sets);
}
VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, std::uint32_t, std::uint32_t, const void*) {}
VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers(VkCommandBuffer, std::uint32_t, std::uint32_t, const VkBuffer*, const VkDeviceSize*) {}
VKAPI_ATTR void VKAPI_CALL vkCmdSetViewport(VkCommandBuffer, std::uint32_t, std::uint32_t, const VkViewport*) {}
VKAPI_ATTR void VKAPI_CALL vkCmdSetScissor(VkCommandBuffer, std::uint32_t, std::uint32_t, const VkRect2D*) {}
VKAPI_ATTR void VKAPI_CALL vkCmdDraw(VkCommandBuffer, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
}
namespace mgfx::vk {
DescriptorSetLayoutBuilder& DescriptorSetLayoutBuilder::addBinding(std::uint32_t, VkDescriptorType, VkShaderStageFlags, std::uint32_t) { return *this; }
VkDescriptorSetLayout DescriptorSetLayoutBuilder::build(VkDevice) const {
    ++layoutCreates; REQUIRE(layout == VK_NULL_HANDLE, "duplicate prepare refuses before native work"); return layout = ::handle<VkDescriptorSetLayout>(++nextHandle);
}
DescriptorAllocator::DescriptorAllocator(Context& ctx, std::uint32_t, const std::vector<VkDescriptorPoolSize>&) : m_ctx(&ctx) {}
DescriptorAllocator::~DescriptorAllocator() { CHECK(live.empty()); }
VkDescriptorSet DescriptorAllocator::allocate(VkDescriptorSetLayout l) {
    CHECK(l == layout); ++attempts; if (inject(Failure::Set)) throw std::runtime_error("set failure");
    auto s = ::handle<VkDescriptorSet>(++nextHandle); CHECK(live.insert(s).second && acquired.insert(s).second); return s;
}
void DescriptorAllocator::free(VkDescriptorSet s) noexcept {
    REQUIRE(s != sentinel && live.erase(s) == 1 && released.insert(s).second, "descriptor duplicate or unrelated release");
    order.push_back(s); images.erase(s);
}
void DescriptorAllocator::reset() { ++resets; }
Pipeline::Pipeline(Context& ctx, const CreateInfo& ci) : m_ctx(&ctx) {
    ++pipelineAttempts; CHECK(ci.setLayouts.size() == 1 && ci.setLayouts[0] == ::layout);
    if (inject(Failure::Pipeline)) throw std::runtime_error("pipeline failure");
    CHECK(!ci.vertexShaderPath.empty() && !ci.fragmentShaderPath.empty());
    std::vector<std::string> paths{ci.vertexShaderPath, ci.fragmentShaderPath};
    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    pipelinePaths.push_back(std::move(paths));
    m_pipeline = ::handle<VkPipeline>(++nextHandle); m_pipelineLayout = ::handle<VkPipelineLayout>(++nextHandle);
}
Pipeline::~Pipeline() { if (tearingDown) checkReleased(); }
void Pipeline::bind(VkCommandBuffer) const noexcept {}
VertexInputDescription vertexInputDescription() { return {}; }
VertexInputDescription textVertexInputDescription() { return {}; }
Buffer::Buffer(Context& ctx, VkDeviceSize size, VkBufferUsageFlags usage, BufferLocation loc, bool)
    : m_ctx(&ctx), m_size(size), m_usage(usage), m_location(loc) {
    ++bufferAttempts; if (inject(Failure::Buffer)) throw std::runtime_error("buffer failure");
    m_buffer = ::handle<VkBuffer>(++nextHandle); CHECK(buffers.insert(m_buffer).second);
    if (loc == BufferLocation::HostVisible) m_mapped = std::malloc(static_cast<std::size_t>(size));
}
Buffer::~Buffer() { checkReleased(); CHECK(buffers.erase(m_buffer) == 1); std::free(m_mapped); }
Image::Image(Context& ctx, const CreateInfo& ci) : m_ctx(&ctx), m_info(ci) {
    m_view = ::handle<VkImageView>(++nextHandle); m_sampler = ::handle<VkSampler>(++nextHandle);
}
Image::~Image() { for (const auto& [set, view] : images) { (void)set; CHECK(view != m_view); } }
FontAtlas::FontAtlas(Context& ctx, std::span<const std::byte>, float, std::uint32_t, bool) {
    if (preparingFontOwner) uncommitted(*preparingFontOwner);
    if (inject(Failure::Font)) throw std::runtime_error("font failure");
    m_image = std::make_unique<Image>(ctx, Image::CreateInfo{});
}
FontAtlas::~FontAtlas() = default;
std::vector<std::byte> readTtfFile(const char*) { return {std::byte{1}}; }
}

void success(mgfx::vk::Context& ctx, mgfx::vk::DescriptorAllocator& allocator, mgfx::vk::Image& white, unsigned frames, bool explicitCleanup) {
    reset();
    {
        mgfx::TextPassConfig cfg; cfg.framesInFlight = frames; cfg.maxTextGlyphsPerFrame = 4;
        mgfx::TextPass pass(&ctx, &allocator, &white, cfg); uncommitted(pass); pass.prepare();
        CHECK(pipelinePaths.size() == 1 && !pass.hasFont() && !pass.hasGlyphs(0));
        const auto acceptedPaths = pipelinePaths.front();
        const std::vector<std::string> expectedPaths = variedRecipe
            ? std::vector<std::string>{"shaders/alternate.frag.spv", "shaders/alternate.vert.spv"}
            : std::vector<std::string>{"shaders/text.frag.spv", "shaders/text.vert.spv"};
        REQUIRE(acceptedPaths == expectedPaths, "native pipeline uses expected text shaders");
        committed(pass, acceptedPaths);
        auto copy = pass.shaderArtifacts(); copy.paths.clear(); copy.pipelineCount = 99;
        committed(pass, acceptedPaths);
        const int beforeQueries = pipelineAttempts;
        for (int i = 0; i < 3; ++i) committed(pass, acceptedPaths);
        pass.recordCommands(VK_NULL_HANDLE, 0, {100, 100});
        REQUIRE(pipelineAttempts == beforeQueries, "recording and report queries do not construct pipelines");
        REQUIRE(acquired.size() == frames && writes.size() == frames && released.empty(), "initial slot allocations and writes");
        const auto slots = writes;
        for (unsigned i = 0; i < frames; ++i) {
            CHECK(images.at(slots[i]) == white.view());
            pass.emitOverlayRect(i, {0, 0}, {10, 10}, {1, 1, 1, 1}, {100, 100});
            pass.recordCommands(VK_NULL_HANDLE, i, {100, 100});
            REQUIRE(binds.back() == slots[i], "descriptor bind matches frame slot");
        }
        int oldAttempts = attempts, oldLayouts = layoutCreates, oldBuffers = bufferAttempts, oldPipelines = pipelineAttempts;
        bool duplicate = false; try { pass.prepare(); } catch (const std::logic_error&) { duplicate = true; }
        REQUIRE(duplicate && attempts == oldAttempts && layoutCreates == oldLayouts && bufferAttempts == oldBuffers && pipelineAttempts == oldPipelines,
                "duplicate prepare refuses before native work");
        committed(pass, acceptedPaths);
        pass.recordCommands(VK_NULL_HANDLE, frames - 1, {100, 100}); CHECK(binds.back() == slots.back());
        pass.setFont({}, 32.0f, 512);
        CHECK(writes.size() == frames * 2);
        auto fontView = pass.font()->image().view();
        for (unsigned i = 0; i < frames; ++i) CHECK(writes[frames + i] == slots[i] && images.at(slots[i]) == fontView);
        failure = Failure::Font; remaining = 0; rejected([&] { pass.setFont({}, 32.0f, 512); }); failure = Failure::None;
        CHECK(pass.font()->image().view() == fontView);
        pass.setFont({}, 32.0f, 512); CHECK(pass.font()->image().view() != fontView);
        for (unsigned i = 0; i < frames; ++i) CHECK(writes[frames * 2 + i] == slots[i]);
        pass.prepareColorFormat(VK_FORMAT_B8G8R8A8_UNORM); committed(pass, acceptedPaths);
        if (variedRecipe) CHECK(pipelinePaths.back() != acceptedPaths);
        pass.discardPreparedColorFormat(); committed(pass, acceptedPaths);
        failure = Failure::Pipeline; remaining = 0; rejected([&] { pass.prepareColorFormat(VK_FORMAT_B8G8R8A8_UNORM); }); failure = Failure::None;
        committed(pass, acceptedPaths);
        pass.prepareColorFormat(VK_FORMAT_B8G8R8A8_UNORM); committed(pass, acceptedPaths);
        pass.commitPreparedColorFormat(); committed(pass, acceptedPaths);
        CHECK(attempts == oldAttempts && live.size() == frames + 1);
        const int afterFormats = pipelineAttempts;
        pass.recordCommands(VK_NULL_HANDLE, frames - 1, {100, 100}); CHECK(binds.back() == slots.back());
        committed(pass, acceptedPaths);
        REQUIRE(pipelineAttempts == afterFormats, "recording and report queries do not construct pipelines");
        tearingDown = true;
        if (explicitCleanup) { pass.cleanup(); uncommitted(pass); finish(frames); live.insert(sentinel); pass.cleanup(); uncommitted(pass);
            bool refused = false; try { pass.prepare(); } catch (const std::logic_error&) { refused = true; }
            REQUIRE(refused && attempts == oldAttempts, "cleanup must prevent retry"); }
    }
    finish(frames);
}
void partial(mgfx::vk::Context& ctx, mgfx::vk::DescriptorAllocator& allocator, mgfx::vk::Image& white, Failure kind, int after, bool explicitCleanup) {
    reset();
    {
        mgfx::TextPassConfig cfg; cfg.framesInFlight = 3; cfg.maxTextGlyphsPerFrame = 4;
        if (kind == Failure::Font) cfg.fontPath = "fixture.ttf";
        mgfx::TextPass pass(&ctx, &allocator, &white, cfg);
        uncommitted(pass);
        if (kind == Failure::Font) preparingFontOwner = &pass;
        failure = kind; remaining = after; rejected([&] { pass.prepare(); }); failure = Failure::None;
        preparingFontOwner = nullptr; uncommitted(pass);
        const int before = attempts, layouts = layoutCreates;
        bool duplicate = false; try { pass.prepare(); } catch (const std::logic_error&) { duplicate = true; }
        REQUIRE(duplicate && attempts == before && layoutCreates == layouts, "failed prepare remains one-shot");
        tearingDown = true;
        if (explicitCleanup) { pass.cleanup(); uncommitted(pass); pass.cleanup(); uncommitted(pass); }
    }
    finish(kind == Failure::Set ? static_cast<std::size_t>(after) : 3);
}
int main(int argc, char**) {
    variedRecipe = argc > 1;
    mgfx::vk::Context ctx; mgfx::vk::DescriptorAllocator allocator(ctx, 16, {});
    mgfx::vk::Image white(ctx, {});
    success(ctx, allocator, white, 1, true); success(ctx, allocator, white, 3, false);
    for (bool cleanup : {false, true}) {
        partial(ctx, allocator, white, Failure::Set, 0, cleanup);
        partial(ctx, allocator, white, Failure::Set, 1, cleanup);
        partial(ctx, allocator, white, Failure::Buffer, 2, cleanup);
        partial(ctx, allocator, white, Failure::Pipeline, 0, cleanup);
        partial(ctx, allocator, white, Failure::Font, 0, cleanup);
    }
    reset(); { mgfx::TextPassConfig cfg; cfg.fontPath = "fixture.ttf"; mgfx::TextPass pass(&ctx, &allocator, &white, cfg);
        preparingFontOwner = &pass; pass.prepare(); preparingFontOwner = nullptr;
        CHECK(pass.hasFont() && !pass.hasGlyphs(0) && pipelinePaths.size() == 1);
        committed(pass, pipelinePaths.front()); tearingDown = true; pass.cleanup(); uncommitted(pass); } finish(2);
    reset(); { mgfx::TextPassConfig cfg; mgfx::TextPass pass(&ctx, &allocator, &white, cfg); uncommitted(pass); pass.cleanup(); uncommitted(pass);
        bool refused = false; try { pass.prepare(); } catch (const std::logic_error&) { refused = true; }
        REQUIRE(refused && attempts == 0 && layoutCreates == 0, "cleanup before preparation prevents native work"); } finish(0);
    reset(); { mgfx::TextPassConfig cfg; cfg.enabled = false; mgfx::TextPass pass(&ctx, &allocator, &white, cfg); uncommitted(pass); pass.prepare(); pass.prepare(); uncommitted(pass); CHECK(attempts == 0 && layoutCreates == 0); } finish(0);
    std::puts("text owner lifecycle: passed");
}
