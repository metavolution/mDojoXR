// The actual retired-slot descriptor writer is extracted by the Python runner.
// Only its native owners are doubled; vkUpdateDescriptorSets is the test sink.
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/SceneTargetShape.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/WaterReceiverSurface.h"
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

template<class T> T handle(std::uintptr_t value) { return reinterpret_cast<T>(value); }
struct Write { VkDescriptorSet set; std::uint32_t binding; VkDescriptorImageInfo image; };
static std::vector<Write> observed;
extern "C" VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(
    VkDevice, std::uint32_t count, const VkWriteDescriptorSet* writes,
    std::uint32_t, const VkCopyDescriptorSet*) {
    for (std::uint32_t i = 0; i < count; ++i) {
        assert(writes[i].descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        assert(writes[i].descriptorCount == 1 && writes[i].pImageInfo);
        observed.push_back({writes[i].dstSet, writes[i].dstBinding, *writes[i].pImageInfo});
    }
}
namespace mgfx {
namespace vk {
struct Image {
    VkDescriptorImageInfo descriptorInfo() const {
        return {handle<VkSampler>(1), handle<VkImageView>(2), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    }
};
struct Device { VkDevice logical() const { return handle<VkDevice>(3); } };
struct Context { Device value; Device& device() { return value; } };
struct Buffer {
    std::array<unsigned char, sizeof(pbr::WaterViewParams)> bytes{};
    unsigned writes = 0;
    Buffer() { bytes.fill(0xa5); }
    void write(const void* data, std::size_t size, std::size_t offset) {
        assert(offset == offsetof(pbr::WaterViewParams, opticalDepth) && size == sizeof(math::vec4));
        std::memcpy(bytes.data() + offset, data, size);
        ++writes;
    }
    math::vec4 opticalDepth() const {
        math::vec4 result;
        std::memcpy(&result, bytes.data() + offsetof(pbr::WaterViewParams, opticalDepth), sizeof(result));
        return result;
    }
};
}
struct HDRPass {
    struct Target { VkImageView view; };
    bool allocated = true;
    bool resourcesReady = true;
    unsigned opaqueViewCount = 2;
    struct Config { VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT; } cfg;
    SceneTargetShape shape{2, {{{64, 32}, {64, 32}}}};
    std::array<Target, 4> colors{{{handle<VkImageView>(10)}, {handle<VkImageView>(11)},
                                {handle<VkImageView>(12)}, {handle<VkImageView>(13)}}};
    std::array<Target, 4> depths{{{handle<VkImageView>(20)}, {handle<VkImageView>(21)},
                                {handle<VkImageView>(22)}, {handle<VkImageView>(23)}}};
    std::array<Target, 4> intervals{{{handle<VkImageView>(40)}, {handle<VkImageView>(41)},
                                   {handle<VkImageView>(42)}, {handle<VkImageView>(43)}}};
    bool opaqueSceneTargetsAllocated() const { return allocated; }
    bool refractionRuntimeResourcesAvailable() const { return resourcesReady; }
    bool opaqueViewActive(unsigned view) const noexcept { return view < opaqueViewCount; }
    const Config& config() const { return cfg; }
    const SceneTargetShape& targetShape() const { return shape; }
    const Target& opaqueSceneTarget(unsigned frame, unsigned view) const {
        assert(opaqueViewActive(view));
        return colors.at(frame * 2 + view);
    }
    const Target& opaqueDepthTarget(unsigned frame, unsigned view) const {
        assert(opaqueViewActive(view));
        return (cfg.samples == VK_SAMPLE_COUNT_4_BIT ? intervals : depths).at(frame * 2 + view);
    }
    VkSampler opaqueSceneSampler() const { return handle<VkSampler>(30); }
    VkSampler depthSampler() const { return handle<VkSampler>(31); }
};
struct PostProcessPipeline { HDRPass* owner; HDRPass* hdrPass() { return owner; } };
struct ViewOrchestrator {
    static constexpr auto kMaxPresentationViews = PresentationResourceKey::kMaxViews;
    bool m_sourcesBound = true;
    std::uint32_t m_framesInFlight = 2;
    std::vector<bool> m_opaqueSceneSamplingActive{false, false};
    std::vector<std::unique_ptr<vk::Buffer>> m_planarBuffers;
    struct Sources { PostProcessPipeline* postPipeline; vk::Image* blackStubHDR; } m_sources;
    vk::Context* m_context;
    VkDescriptorSet translucentViewSet(unsigned frame, unsigned view) const {
        return handle<VkDescriptorSet>(100 + frame * 2 + view);
    }
    void setOpaqueSceneSampling(std::uint32_t frameIndex, bool admitted) noexcept;
};
#include "opaque_scene_descriptor_binding.inc"
}

int main() {
    using namespace mgfx;
    static_assert(sizeof(pbr::WaterViewParams) == 160);
    static_assert(offsetof(pbr::WaterViewParams, opticalDepth) == 144);
    HDRPass hdr;
    PostProcessPipeline post{&hdr};
    vk::Image stub;
    vk::Context context;
    ViewOrchestrator views;
    views.m_sources = {&post, &stub}; views.m_context = &context;
    for (unsigned slot = 0; slot < 4; ++slot) views.m_planarBuffers.push_back(std::make_unique<vk::Buffer>());
    const auto invoke = [&](unsigned frame, bool admitted, bool changed) {
        std::array<unsigned, 4> before{};
        for (unsigned i = 0; i < 4; ++i) before[i] = views.m_planarBuffers[i]->writes;
        views.setOpaqueSceneSampling(frame, admitted);
        for (unsigned i = 0; i < 4; ++i) {
            const unsigned expected = changed && i / 2 == frame ? 1 : 0;
            assert(views.m_planarBuffers[i]->writes == before[i] + expected);
            for (unsigned j = 0; j < offsetof(pbr::WaterViewParams, opticalDepth); ++j)
                assert(views.m_planarBuffers[i]->bytes[j] == 0xa5);
        }
    };
    const auto check = [&](unsigned frame, bool admitted) {
        assert(observed.size() == 4);
        for (unsigned view = 0; view < 2; ++view) {
            const bool active = admitted && hdr.opaqueViewActive(view);
            const auto& color = observed[view * 2];
            const auto& depth = observed[view * 2 + 1];
            assert(color.set == views.translucentViewSet(frame, view) && depth.set == color.set);
            assert(color.binding == pbr::kOpaqueSceneMapBinding);
            assert(depth.binding == pbr::kOpaqueDepthMapBinding);
            assert(color.image.imageView == (active ? hdr.colors[frame * 2 + view].view : stub.descriptorInfo().imageView));
            assert(depth.image.imageView == (active ? hdr.opaqueDepthTarget(frame, view).view : stub.descriptorInfo().imageView));
            assert(color.image.sampler == (active ? hdr.opaqueSceneSampler() : stub.descriptorInfo().sampler));
            assert(depth.image.sampler == (active ? hdr.depthSampler() : stub.descriptorInfo().sampler));
            const bool interval = active && hdr.cfg.samples == VK_SAMPLE_COUNT_4_BIT;
            assert(depth.image.imageLayout == (active && !interval ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL));
            assert(views.m_planarBuffers[frame * 2 + view]->opticalDepth() == math::vec4(interval ? 1.f : 0.f, 0.f, 0.f, 0.f));
        }
        observed.clear();
    };
    invoke(0, true, true); check(0, true);
    invoke(0, true, false); assert(observed.empty()); // No recurring descriptor or UBO churn.
    invoke(1, true, true); check(1, true); // Exact retired frame and eye.
    invoke(0, false, true); check(0, false);
    hdr.cfg.samples = VK_SAMPLE_COUNT_4_BIT;
    invoke(0, true, true); check(0, true);
    assert(views.m_planarBuffers[2]->opticalDepth().x == 0.f && views.m_planarBuffers[3]->opticalDepth().x == 0.f);
    invoke(0, true, false); assert(observed.empty());
    invoke(0, false, true); check(0, false);
    hdr.opaqueViewCount = 1; // Base shape still has two full-size views.
    invoke(0, true, true); check(0, true);
    invoke(0, true, false); assert(observed.empty());
    invoke(1, false, true); check(1, false);
    invoke(1, true, true); check(1, true);
    // The production generation refresh resets admission only for the retired
    // frame and replaces its stubs before the next admission write.
    hdr.colors[0].view = handle<VkImageView>(110);
    hdr.intervals[0].view = handle<VkImageView>(140);
    views.m_opaqueSceneSamplingActive[0] = false;
    invoke(0, true, true); check(0, true);
    invoke(0, true, false); assert(observed.empty());
    invoke(0, false, true); check(0, false);
    hdr.opaqueViewCount = 2;
    hdr.resourcesReady = false;
    invoke(0, true, false); assert(observed.empty());
    hdr.resourcesReady = true;
    hdr.shape = {}; // Negative control: old extent initialization published no views.
    invoke(0, true, true); check(0, false);
    invoke(0, false, true); check(0, false);
    hdr.allocated = false;
    invoke(0, true, false); assert(observed.empty());
    invoke(2, true, false); assert(observed.empty());
    views.m_sourcesBound = false;
    invoke(0, true, false); assert(observed.empty());
}
