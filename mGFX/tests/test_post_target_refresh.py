"""Exercise the real post target transaction with allocation-free owner doubles."""
from pathlib import Path
import os
import re
import subprocess
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'build-slice-checks/post-target-refresh'


def block(source, marker):
    if source.count(marker) != 1:
        raise AssertionError(f'production boundary is not unique: {marker}')
    start = source.index(marker)
    brace = source.index('{', start + len(marker) - 1)
    depth = 0
    for token in re.finditer(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]', source[brace:], re.S):
        if token.group() == '{':
            depth += 1
        elif token.group() == '}':
            depth -= 1
            if depth == 0:
                return source[start:brace + token.end()]
    raise AssertionError(f'unclosed production boundary: {marker}')


PREFIX = r'''
#include "mgfx/SceneTargetShape.h"
#include "mgfx/core/ScopeGuard.h"
#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <vector>

static std::size_t allocations = 0;
void* operator new(std::size_t n) { ++allocations; if (auto p = std::malloc(n)) return p; throw std::bad_alloc(); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
static void check(bool ok, const char* message, int line) {
    if (!ok) { std::cerr << "line " << line << ": " << message << '\n'; std::exit(1); }
}
#define CHECK(x) check((x), #x, __LINE__)
static std::array<char, 128> events{};
static std::size_t eventCount = 0;
static void event(char c) { events[eventCount++] = c; }
template <class T> T handle(std::uintptr_t n) { return reinterpret_cast<T>(n); }
extern "C" VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, std::uint32_t, const VkWriteDescriptorSet*, std::uint32_t, const VkCopyDescriptorSet*) {}

namespace mgfx {
namespace pbr { struct ViewBlock {}; struct AtmosphereBlock {}; constexpr auto kPostBloomBinding = 1u; }
namespace vk {
struct Buffer { VkBuffer handle() const { return ::handle<VkBuffer>(1); } VkDeviceSize size() const { return 100; } VkBufferUsageFlags usage() const { return VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT; } };
struct Image { VkImageView view() const { return ::handle<VkImageView>(1); } VkSampler sampler() const { return ::handle<VkSampler>(1); } VkDescriptorImageInfo descriptorInfo() const { return {}; } };
struct Device { VkDevice logical() const { return ::handle<VkDevice>(1); } };
struct Context { Device device() const { return {}; } };
}
static SceneTargetShape makeShape(std::uint32_t views, VkExtent2D e) {
    SceneTargetShape s; s.viewCount = views; for (std::uint32_t i = 0; i < views; ++i) s.viewExtents[i] = e; return s;
}
struct HdrConfig { std::uint32_t framesInFlight = 2; VkFormat depthFormat = VK_FORMAT_D32_SFLOAT; };
struct Config { std::uint32_t framesInFlight = 2; vk::Image* blackStubHDR = nullptr; };
static HdrConfig makeHdrPassConfig(const Config& c, VkFormat d) { return {c.framesInFlight, d}; }
struct HDR {
    struct Target { VkImage image; VkImageView view; VkExtent2D extent; };
    HdrConfig cfg{}; SceneTargetShape accepted = makeShape(2, {100, 80}); SceneTargetShape candidate{};
    bool pending = false; bool fail = false;
    void initialize(VkExtent2D e) { accepted = makeShape(accepted.viewCount, e); }
    const HdrConfig& config() const { return cfg; }
    const SceneTargetShape& targetShape() const { return accepted; }
    VkExtent2D extent() const { return accepted.viewExtents[0]; }
    const Target& hdrTarget(std::uint32_t f, std::uint32_t v) const {
        static Target t; const auto id = 100 + f * 2 + v + (accepted.viewExtents[0].width == 100 ? 0 : 1000);
        t = {::handle<VkImage>(id), ::handle<VkImageView>(id), accepted.storageExtent(v)}; return t;
    }
    bool prepareTargetsIfNeeded(VkExtent2D e, HdrConfig) {
        candidate = makeShape(accepted.viewCount, e); pending = !(candidate == accepted);
        if (fail) throw std::runtime_error("hdr failure");
        return pending;
    }
    void commitPreparedTargets() { event('H'); if (pending) accepted = candidate; pending = false; }
    void discardPreparedTargets() { pending = false; }
};
struct TAA {
    SceneTargetShape accepted = makeShape(2, {100, 80}); SceneTargetShape candidate{}; bool pending = false; bool fail = false; bool bypass = false;
    void initialize(const SceneTargetShape& s, std::uint32_t) { accepted = s; }
    bool isBypassed(std::uint32_t, std::uint32_t v) const { return bypass && v == 0; }
    VkImage resolvedImage(std::uint32_t f, std::uint32_t v) const { return ::handle<VkImage>(200 + f * 2 + v + (accepted.viewExtents[0].width == 100 ? 0 : 1000)); }
    VkImageView resolvedTarget(std::uint32_t f, std::uint32_t v) const { return ::handle<VkImageView>(200 + f * 2 + v + (accepted.viewExtents[0].width == 100 ? 0 : 1000)); }
    const SceneTargetShape& targetShape() const { return accepted; }
    bool prepareTargetsIfNeeded(const SceneTargetShape& s, std::uint32_t) {
        candidate = s; pending = !(candidate == accepted); if (fail) throw std::runtime_error("taa failure"); return pending;
    }
    void commitPreparedTargets() { event('T'); if (pending) accepted = candidate; pending = false; }
    void discardPreparedTargets() { pending = false; }
};
struct Post {
    std::vector<VkDescriptorSet> sets = std::vector<VkDescriptorSet>(4, ::handle<VkDescriptorSet>(1));
    void prepare() {} void initDescriptors(const std::vector<vk::Buffer*>&, const std::vector<vk::Buffer*>&) {}
    std::vector<VkDescriptorSet>& descriptorSets() { return sets; }
};
struct Bloom {
    HdrConfig cfg{}; SceneTargetShape accepted = makeShape(2, {100, 80}); SceneTargetShape candidate{};
    SceneTargetShape runtimeShape{}; bool pending = false; bool fail = false; bool validationFail = false;
    const VkImageView* lastData = nullptr; std::size_t lastCapacity = 0; std::array<VkImageView, 4> lastViews{};
    const HdrConfig& config() const { return cfg; }
    void capture(const std::vector<VkImageView>& v) { lastData = v.data(); lastCapacity = v.capacity(); for (std::size_t i=0;i<v.size();++i) lastViews[i]=v[i]; }
    void initialize(const SceneTargetShape& s, const std::vector<VkImageView>& v, const std::vector<VkDescriptorSet>&) { accepted=s; capture(v); }
    void ensureRuntimeResources(const std::vector<VkImageView>& v, VkExtent2D) { capture(v); }
    bool prepareTargetsIfNeeded(const SceneTargetShape& s) { candidate=s; pending=!(candidate==accepted); if(fail) throw std::runtime_error("bloom failure"); return pending; }
    void validateTargetPublication(const std::vector<VkDescriptorSet>&) { if(validationFail) throw std::runtime_error("validation failure"); }
    void commitPreparedTargets() { event('B'); if(pending) accepted=candidate; pending=false; }
    void discardPreparedTargets() { pending=false; }
    void publishSourceDescriptors(const std::vector<VkImageView>& v, VkExtent2D, bool) { event('S'); capture(v); }
    void publishTargetDescriptors(const std::vector<VkDescriptorSet>&) { event('D'); }
    void refreshRuntimeState(const std::vector<VkImageView>& v, const SceneTargetShape& s) { capture(v); runtimeShape=s; }
};
struct Exposure { void prepare() {} };
class PostProcessPipeline {
public:
    using Config = mgfx::Config;
    struct ColorSource { enum class Kind { HDR, TAA }; Kind kind; VkImage image; VkImageView view; VkExtent2D extent; };
    Config m_config{}; struct { bool taaPass = true; } m_ownership;
    HDR hdr; TAA taa; Bloom bloom; Post post; vk::Image black; vk::Context ctx;
    HDR* m_hdrPass = &hdr; TAA* m_taaPass = &taa; Bloom* m_bloomPass = &bloom; Post* m_postProcessPass = &post;
    Exposure* m_autoExposurePass = nullptr; vk::Context* m_ctx = &ctx;
    bool m_initialized = false, m_initializationAttempted = false;
    SceneTargetShape m_targetShape{}; std::uint64_t m_targetGeneration = 0;
    std::vector<VkImageView> m_colorSourceViews;
    void bindExposureDescriptors() {} void publishTargetDescriptors() noexcept { event('P'); }
    ColorSource resolveColorSource(std::uint32_t, std::uint32_t) const;
    void fillColorSourceViews() noexcept;
    void initialize(VkExtent2D, const std::vector<vk::Buffer*>&, const std::vector<vk::Buffer*>&);
    bool prepareTargetsIfNeeded(VkExtent2D, VkFormat);
    void commitPreparedTargets() noexcept;
    void discardPreparedTargets() noexcept;
    bool recreateTargetsIfNeeded(VkExtent2D, VkFormat);
    void refreshRuntimeState(); void publishRuntimeState();
'''

SUFFIX = r'''
} // namespace mgfx
using namespace mgfx;
static bool eventsAre(const char* expected) {
    std::size_t n = 0; while (expected[n]) { if (n >= eventCount || events[n] != expected[n]) return false; ++n; } return n == eventCount;
}
static void initialize(PostProcessPipeline& p, unsigned views = 2, bool bloom = true) {
    p.hdr.accepted = makeShape(views, {100, 80});
    p.m_config.blackStubHDR = &p.black;
    if (!bloom) p.m_bloomPass = nullptr;
    vk::Buffer buffer; std::vector<vk::Buffer*> viewBuffers(4, &buffer), atmosphereBuffers(2, &buffer);
    p.initialize({100, 80}, viewBuffers, atmosphereBuffers);
    eventCount = 0;
}
static void verifyFailure(PostProcessPipeline& p) {
    CHECK(!p.m_preparedTargetRefresh); CHECK(!p.hdr.pending && !p.taa.pending && !p.bloom.pending);
    CHECK(p.m_targetGeneration == 1); CHECK(p.m_targetShape == makeShape(p.hdr.accepted.viewCount, {100,80}));
    CHECK(p.hdr.accepted == p.m_targetShape && p.taa.accepted == p.m_targetShape && p.bloom.accepted == p.m_targetShape);
    CHECK(eventCount == 0);
}
static void failuresAndPublication(unsigned views) {
    PostProcessPipeline p; initialize(p, views);
    const auto* data = p.m_colorSourceViews.data(); const auto capacity = p.m_colorSourceViews.capacity();
    CHECK(data != nullptr && p.m_colorSourceViews.size() == 4 && capacity >= 4);
    p.taa.bypass = true;
    p.refreshRuntimeState(); CHECK(p.bloom.lastViews[0] == handle<VkImageView>(100));
    CHECK(p.bloom.lastViews[1] == handle<VkImageView>(201)); CHECK(p.bloom.lastData == data);
    eventCount = 0;
    p.hdr.fail=true; try { (void)p.prepareTargetsIfNeeded({120,90}, VK_FORMAT_UNDEFINED); CHECK(false); } catch (const std::runtime_error&) {} p.hdr.fail=false; verifyFailure(p);
    p.taa.fail=true; try { (void)p.prepareTargetsIfNeeded({120,90}, VK_FORMAT_UNDEFINED); CHECK(false); } catch (const std::runtime_error&) {} p.taa.fail=false; verifyFailure(p);
    p.bloom.fail=true; try { (void)p.prepareTargetsIfNeeded({120,90}, VK_FORMAT_UNDEFINED); CHECK(false); } catch (const std::runtime_error&) {} p.bloom.fail=false; verifyFailure(p);
    p.bloom.validationFail=true; try { (void)p.prepareTargetsIfNeeded({120,90}, VK_FORMAT_UNDEFINED); CHECK(false); } catch (const std::runtime_error&) {} p.bloom.validationFail=false; verifyFailure(p);
    p.post.sets[0] = VK_NULL_HANDLE; try { (void)p.prepareTargetsIfNeeded({120,90}, VK_FORMAT_UNDEFINED); CHECK(false); } catch (const std::runtime_error&) {} p.post.sets[0] = handle<VkDescriptorSet>(1); verifyFailure(p);
    p.post.sets.pop_back(); try { (void)p.prepareTargetsIfNeeded({120,90}, VK_FORMAT_UNDEFINED); CHECK(false); } catch (const std::runtime_error&) {} p.post.sets.push_back(handle<VkDescriptorSet>(1)); verifyFailure(p);
    CHECK(p.prepareTargetsIfNeeded({120,90}, VK_FORMAT_UNDEFINED));
    CHECK(p.hdr.candidate == makeShape(views, {120,90})); CHECK(p.taa.candidate == p.hdr.candidate && p.bloom.candidate == p.hdr.candidate);
    p.refreshRuntimeState(); CHECK(p.bloom.runtimeShape == makeShape(views, {100,80}));
    for (std::uint32_t f = 0; f < 2; ++f) {
        CHECK(p.bloom.lastViews[f * 2] == handle<VkImageView>(100 + f * 2));
        CHECK(p.bloom.lastViews[f * 2 + 1] == handle<VkImageView>(201 + f * 2));
    }
    eventCount = 0; p.commitPreparedTargets(); CHECK(eventsAre("HTBSDP"));
    CHECK(p.m_targetGeneration == 2 && p.m_targetShape == makeShape(views, {120,90})); CHECK(!p.m_preparedTargetRefresh);
    CHECK(p.bloom.lastData == data && p.m_colorSourceViews.data() == data && p.m_colorSourceViews.capacity() == capacity);
    for (std::uint32_t f = 0; f < 2; ++f) {
        CHECK(p.bloom.lastViews[f * 2] == handle<VkImageView>(1100 + f * 2));
        CHECK(p.bloom.lastViews[f * 2 + 1] == handle<VkImageView>(1201 + f * 2));
    }
    eventCount = 0; p.commitPreparedTargets(); CHECK(eventCount == 0 && p.m_targetGeneration == 2);
    CHECK(p.prepareTargetsIfNeeded({130,100}, VK_FORMAT_UNDEFINED)); p.discardPreparedTargets();
    CHECK(!p.m_preparedTargetRefresh && !p.hdr.pending && !p.taa.pending && !p.bloom.pending);
    CHECK(p.prepareTargetsIfNeeded({130,100}, VK_FORMAT_UNDEFINED));
    CHECK(!p.prepareTargetsIfNeeded({0,100}, VK_FORMAT_UNDEFINED)); CHECK(!p.m_preparedTargetRefresh && !p.hdr.pending && !p.taa.pending && !p.bloom.pending);
    CHECK(!p.prepareTargetsIfNeeded({120,90}, VK_FORMAT_UNDEFINED)); CHECK(!p.m_preparedTargetRefresh && !p.hdr.pending && !p.taa.pending && !p.bloom.pending);
    p.m_targetGeneration = std::numeric_limits<std::uint64_t>::max();
    bool overflow = false; try { (void)p.prepareTargetsIfNeeded({140,110}, VK_FORMAT_UNDEFINED); } catch (const std::overflow_error&) { overflow = true; }
    CHECK(overflow && !p.m_preparedTargetRefresh && !p.hdr.pending && !p.taa.pending && !p.bloom.pending);
    CHECK(p.m_targetShape == makeShape(views, {120,90}));
    p.m_targetGeneration = 2;
    eventCount = 0; const auto before = allocations;
    p.refreshRuntimeState(); CHECK(p.recreateTargetsIfNeeded({140,110}, VK_FORMAT_UNDEFINED));
    CHECK(allocations == before); CHECK(p.m_colorSourceViews.data() == data && p.bloom.lastCapacity == capacity);
}
static void hdrOnlyBloom() {
    PostProcessPipeline p;
    p.m_taaPass = nullptr; p.m_ownership.taaPass = false;
    initialize(p);
    const auto* data = p.m_colorSourceViews.data(); const auto capacity = p.m_colorSourceViews.capacity();
    CHECK(data != nullptr && p.m_colorSourceViews.size() == 4);
    eventCount = 0; const auto before = allocations;
    p.refreshRuntimeState();
    for (std::uint32_t i = 0; i < 4; ++i) CHECK(p.bloom.lastViews[i] == handle<VkImageView>(100 + i));
    CHECK(p.recreateTargetsIfNeeded({120,90}, VK_FORMAT_UNDEFINED));
    CHECK(eventsAre("PHBSDP"));
    for (std::uint32_t i = 0; i < 4; ++i) CHECK(p.bloom.lastViews[i] == handle<VkImageView>(1100 + i));
    CHECK(p.bloom.lastData == data && p.m_colorSourceViews.data() == data && p.m_colorSourceViews.capacity() == capacity);
    CHECK(allocations == before);
}
static void noBloomAndOverflow() {
    PostProcessPipeline p; initialize(p, 1, false);
    CHECK(p.m_colorSourceViews.empty() && p.m_colorSourceViews.capacity() == 0);
    eventCount = 0; const auto before = allocations;
    p.refreshRuntimeState(); CHECK(p.recreateTargetsIfNeeded({120,90}, VK_FORMAT_UNDEFINED));
    CHECK(allocations == before); CHECK(p.m_colorSourceViews.empty());
    CHECK(p.m_targetGeneration == 2 && eventsAre("PHTP"));
    p.m_targetGeneration = std::numeric_limits<std::uint64_t>::max(); eventCount = 0;
    CHECK(!p.prepareTargetsIfNeeded({120,90}, VK_FORMAT_UNDEFINED));
    bool threw = false; try { (void)p.prepareTargetsIfNeeded({130,90}, VK_FORMAT_UNDEFINED); } catch (const std::overflow_error&) { threw = true; }
    CHECK(threw && !p.m_preparedTargetRefresh && !p.hdr.pending && !p.taa.pending);
    CHECK(p.m_targetGeneration == std::numeric_limits<std::uint64_t>::max() && p.m_targetShape == makeShape(1, {120,90})); CHECK(eventCount == 0);
}
int main() { failuresAndPublication(1); failuresAndPublication(2); hdrOnlyBloom(); noBloomAndOverflow(); std::cout << "post target refresh contract passed\n"; }
'''


def main():
    header = (ROOT / 'mGFX/src/PostProcessPipeline.h').read_text()
    source = (ROOT / 'mGFX/src/PostProcessPipeline.cpp').read_text()
    prepared = block(header, '    struct PreparedTargetRefresh {') + ';\n'
    markers = [
        'PostProcessPipeline::ColorSource PostProcessPipeline::resolveColorSource(',
        'void PostProcessPipeline::fillColorSourceViews(',
        'void PostProcessPipeline::initialize(',
        'bool PostProcessPipeline::prepareTargetsIfNeeded(',
        'void PostProcessPipeline::commitPreparedTargets(',
        'void PostProcessPipeline::discardPreparedTargets(',
        'bool PostProcessPipeline::recreateTargetsIfNeeded(',
        'void PostProcessPipeline::refreshRuntimeState(',
        'void PostProcessPipeline::publishRuntimeState(',
    ]
    methods = '\n\n'.join(block(source, marker) for marker in markers)
    OUT.mkdir(parents=True, exist_ok=True)
    cpp = OUT / 'contract.cpp'
    binary = OUT / 'contract'
    cpp.write_text(PREFIX + prepared + '\n    std::optional<PreparedTargetRefresh> m_preparedTargetRefresh;\n};\n' + methods + '\n' + SUFFIX)
    command = ['c++', '-std=c++23', '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined',
               '-fno-sanitize-recover=all', '-I', str(ROOT / 'mGFX/include'), str(cpp), '-o', str(binary)]
    env = dict(os.environ, TMPDIR=str(OUT))
    subprocess.run(command, cwd=ROOT, env=env, check=True, timeout=60)
    subprocess.run([str(binary)], cwd=ROOT, env=env, check=True, timeout=15)


if __name__ == '__main__':
    main()
