// Host-only fixture: compile the real PostProcessPass declaration and updater.
// Pre-include dependencies so exposing private fixture state does not affect them.
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/Image.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/IRenderPass.h"
#include "mgfx/RenderQuality.h"
#include "mgfx/PostEffectCatalog.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/FrameRenderTypes.h"
#include "mgfx/RenderTelemetry.h"
#include "mgfx/CommittedShaderArtifacts.h"
#include "mgfx/vk/FrameGpuTiming.h"
#include "mgfx/vk/Buffer.h"
#include <array>
#include <stdexcept>
#include <vector>
#include <memory>
#include <type_traits>
#include <cstdio>
#include <cstdlib>
#define private public
#include "PostProcessPass.h"
#undef private

using namespace mgfx;
static_assert(std::is_same_v<decltype(std::declval<PostProcessPass&>().descriptorSets()),
                             const std::vector<VkDescriptorSet>&>, "POST_BORROW_TYPE_CONTRACT");
static_assert(noexcept(std::declval<PostProcessPass&>().updateDepthAndNormalsDescriptor(
    0, 0, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE)));

struct Write { VkDescriptorSet set; unsigned binding; VkImageView view; VkSampler sampler; VkImageLayout layout; };
std::vector<Write> writes;
extern "C" VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(
    VkDevice, uint32_t count, const VkWriteDescriptorSet* updates, uint32_t copies, const VkCopyDescriptorSet*) {
    if (count != 2 || copies != 0) std::abort();
    for (unsigned i = 0; i < count; ++i) {
        const auto& w = updates[i];
        if (w.sType != VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET || w.descriptorCount != 1 ||
            w.descriptorType != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER || !w.pImageInfo) std::abort();
        writes.push_back({w.dstSet, w.dstBinding, w.pImageInfo->imageView,
                          w.pImageInfo->sampler, w.pImageInfo->imageLayout});
    }
}
namespace mgfx {
// Trivial lifecycle doubles let us exercise the real class without engine/GPU setup.
PostProcessPass::PostProcessPass(vk::Context* ctx, vk::DescriptorAllocator* alloc,
    std::uint32_t frames, VkFormat fmt, const RenderQuality& quality)
    : m_ctx(ctx), m_descAlloc(alloc), m_framesInFlight(frames), m_colorFormat(fmt),
      m_quality(quality), m_usesLeanShader(false) {} // This double creates no lean pipeline.
PostProcessPass::~PostProcessPass() = default;
PostProcessPass::DescriptorLayoutOwner::~DescriptorLayoutOwner() = default;
void PostProcessPass::prepare() {}
void PostProcessPass::cleanup() {}
void PostProcessPass::execute(const vk::FrameContext&) {}
namespace vk { Pipeline::~Pipeline() {} Image::~Image() {} Buffer::~Buffer() {} }
// ACTUAL_UPDATER
}

template<class T> T handle(std::uintptr_t n) { return reinterpret_cast<T>(n); }
void require(bool condition, const char* message) {
    if (!condition) { std::fprintf(stderr, "POST_TEST_FAILURE: %s\n", message); std::exit(1); }
}
int main() {
    vk::Context context; RenderQuality quality{};
    PostProcessPass pass(&context, nullptr, 2, VK_FORMAT_UNDEFINED, quality);
    auto view = handle<VkImageView>(10); auto sampler = handle<VkSampler>(20);
    auto nv = handle<VkImageView>(11); auto ns = handle<VkSampler>(21);
    auto lookupFails = [&](unsigned frame, unsigned eye, bool keyError) {
        try { (void)pass.descriptorSet(frame, eye); require(false, "lookup accepted unavailable slot"); }
        catch (const std::out_of_range&) { require(keyError, "wrong exception for missing slot"); }
        catch (const std::logic_error&) { require(!keyError, "invalid key lost out_of_range"); }
    };
    lookupFails(2, 0, true); lookupFails(0, 2, true); lookupFails(0, 0, false);
    pass.m_postSets = {handle<VkDescriptorSet>(101), VK_NULL_HANDLE,
                       handle<VkDescriptorSet>(103), handle<VkDescriptorSet>(104)};
    lookupFails(0, 1, false);
    const auto& borrowed = pass.descriptorSets();
    require(&borrowed == &pass.m_postSets && borrowed.size() == 4 &&
            pass.descriptorSet(1, 0) == borrowed[2] && pass.descriptorSet(1, 1) == borrowed[3], "borrow identity/index");
    require(writes.empty(), "lookup wrote descriptors");
    pass.m_boundHandles.resize(4);
    // Give every field distinct non-null data so silent changes are observable.
    for (unsigned i = 0; i < 4; ++i) {
        auto& c = pass.m_boundHandles[i];
        c.hdrView = handle<VkImageView>(30 + i); c.hdrSampler = handle<VkSampler>(40 + i);
        c.depthView = handle<VkImageView>(50 + i); c.depthSampler = handle<VkSampler>(60 + i);
        c.normalsView = handle<VkImageView>(70 + i); c.normalsSampler = handle<VkSampler>(80 + i);
        c.exposureBuffer = handle<VkBuffer>(90 + i);
    }
    const auto original = pass.m_boundHandles;
    auto unchanged = [&](const auto& expected) {
        if (expected.size() != pass.m_boundHandles.size()) return false;
        for (std::size_t i = 0; i < expected.size(); ++i) {
            const auto& a = expected[i]; const auto& b = pass.m_boundHandles[i];
            if (a.hdrView != b.hdrView || a.hdrSampler != b.hdrSampler ||
                a.depthView != b.depthView || a.depthSampler != b.depthSampler ||
                a.normalsView != b.normalsView || a.normalsSampler != b.normalsSampler ||
                a.exposureBuffer != b.exposureBuffer) return false;
        }
        return true;
    };
    auto update = [&](unsigned f, unsigned v) { pass.updateDepthAndNormalsDescriptor(f, v, view, sampler, nv, ns); };
    update(2, 0); update(0, 2); update(0, 1);
    require(writes.empty(), "invalid key or null destination wrote descriptors");
    require(unchanged(original), "invalid call mutated cache");
    std::fprintf(stderr, "POST_TEST_STAGE: short set\n");
    pass.m_postSets.resize(2); update(1, 0);
    require(writes.empty() && unchanged(original), "short sets changed state");
    pass.m_postSets.resize(4); pass.m_postSets[2] = handle<VkDescriptorSet>(103); pass.m_postSets[3] = handle<VkDescriptorSet>(104);
    std::fprintf(stderr, "POST_TEST_STAGE: short cache\n");
    pass.m_boundHandles.resize(2); const auto shortCache = pass.m_boundHandles; update(1, 0);
    require(writes.empty() && unchanged(shortCache), "short cache changed state");
    pass.m_boundHandles.clear(); pass.m_boundHandles.resize(4);
    update(0, 0); update(1, 0); update(1, 1);
    require(writes.size() == 6, "independent frame/view writes missing");
    for (unsigned i = 0; i < 3; ++i) {
        auto expected = pass.m_postSets[i == 0 ? 0 : i + 1];
        const auto& d = writes[i * 2]; const auto& n = writes[i * 2 + 1];
        require(d.set == expected && n.set == expected && d.binding == pbr::kPostDepthBinding &&
                n.binding == pbr::kPostNormalBinding && d.view == view && d.sampler == sampler &&
                n.view == nv && n.sampler == ns && d.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
                n.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, "incorrect slot or binding payload");
    }
    update(0, 0); update(1, 0); update(1, 1);
    require(writes.size() == 6, "unchanged cache did not suppress writes");
    auto other = handle<VkImageView>(12);
    pass.updateDepthAndNormalsDescriptor(1, 0, other, sampler, nv, ns);
    require(writes.size() == 8 && writes[6].set == pass.m_postSets[2] &&
            pass.m_boundHandles[0].depthView == view && pass.m_boundHandles[2].depthView == other &&
            pass.m_boundHandles[3].depthView == view, "slot caches not independent");
    struct Inputs { VkImageView depth; VkSampler depthSampler; VkImageView normals; VkSampler normalsSampler; };
    const Inputs nullCases[] = {{VK_NULL_HANDLE, sampler, nv, ns}, {view, VK_NULL_HANDLE, nv, ns},
                                {view, sampler, VK_NULL_HANDLE, ns}, {view, sampler, nv, VK_NULL_HANDLE}};
    for (const auto& input : nullCases) {
        auto previousSize = writes.size();
        for (unsigned repeat = 0; repeat < 2; ++repeat)
            pass.updateDepthAndNormalsDescriptor(1, 0, input.depth, input.depthSampler,
                                                  input.normals, input.normalsSampler);
        require(writes.size() == previousSize + 4, "null-input repeat/payload/cache");
        for (unsigned repeat = 0; repeat < 2; ++repeat) {
            const auto& d = writes[previousSize + repeat * 2]; const auto& n = writes[previousSize + repeat * 2 + 1];
            require(d.set == pass.m_postSets[2] && n.set == pass.m_postSets[2] &&
                    d.binding == pbr::kPostDepthBinding && n.binding == pbr::kPostNormalBinding &&
                    d.view == input.depth && d.sampler == input.depthSampler &&
                    n.view == input.normals && n.sampler == input.normalsSampler &&
                    d.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && n.layout == d.layout,
                    "null-input repeat/payload/cache");
        }
        const auto& cache = pass.m_boundHandles[2];
        require(cache.depthView == input.depth && cache.depthSampler == input.depthSampler &&
                cache.normalsView == input.normals && cache.normalsSampler == input.normalsSampler &&
                pass.m_boundHandles[0].depthView == view && pass.m_boundHandles[3].depthView == view,
                "null-input repeat/payload/cache");
    }
    std::puts("post descriptor borrowing passed");
}
