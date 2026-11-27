#include <ProceduralMaterialBakePlan.h>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <vector>

namespace mgfx::vk {
struct Pipeline {
    VkPipeline handle() const { return reinterpret_cast<VkPipeline>(0x10); }
    VkPipelineLayout layout() const { return reinterpret_cast<VkPipelineLayout>(0x20); }
};
struct Image {
    VkImage value;
    VkImage handle() const { return value; }
};
}
namespace mgfx::nature {
using detail::BakePlan;
#include "bake_push.inc"
struct BakeProgram { VkDescriptorSet set; std::unique_ptr<vk::Pipeline> pipeline; };
struct SurfaceMaterialImages { std::shared_ptr<vk::Image> albedo, normalMean, mrao; };
}

namespace {
using namespace mgfx::nature;
void require(bool condition, const char* message) {
    if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}
template<class T> T handle(std::uintptr_t value) { return reinterpret_cast<T>(value); }
struct Copy { VkCommandBuffer cmd; VkBuffer buffer; VkImage image; VkImageLayout layout;
              std::uint32_t count; const VkBufferImageCopy* regions; };
struct Fill { VkBuffer buffer; VkDeviceSize offset, size; std::uint32_t value; };
struct Dispatch { std::uint32_t x, y, z; };
std::vector<Copy> copies;
std::vector<Fill> fills;
std::vector<Dispatch> dispatches;
std::vector<BakePush> pushes;
std::vector<VkImageMemoryBarrier> imageBarriers;
unsigned pipelines = 0, descriptorSets = 0;
}

extern "C" {
VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint point, VkPipeline pipeline) {
    require(point == VK_PIPELINE_BIND_POINT_COMPUTE && pipeline == handle<VkPipeline>(0x10), "pipeline binding");
    ++pipelines;
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint point,
    VkPipelineLayout layout, std::uint32_t first, std::uint32_t count, const VkDescriptorSet* sets,
    std::uint32_t dynamicCount, const std::uint32_t*) {
    require(point == VK_PIPELINE_BIND_POINT_COMPUTE && layout == handle<VkPipelineLayout>(0x20) &&
            first == 0 && count == 1 && *sets == handle<VkDescriptorSet>(0x30) && dynamicCount == 0,
            "descriptor binding");
    ++descriptorSets;
}
VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout layout,
    VkShaderStageFlags stages, std::uint32_t offset, std::uint32_t size, const void* values) {
    require(layout == handle<VkPipelineLayout>(0x20) && stages == VK_SHADER_STAGE_COMPUTE_BIT &&
            offset == 0 && size == sizeof(BakePush), "push metadata");
    pushes.push_back(*static_cast<const BakePush*>(values));
}
VKAPI_ATTR void VKAPI_CALL vkCmdDispatch(VkCommandBuffer, std::uint32_t x, std::uint32_t y, std::uint32_t z) {
    dispatches.push_back({x, y, z});
}
VKAPI_ATTR void VKAPI_CALL vkCmdFillBuffer(VkCommandBuffer, VkBuffer buffer, VkDeviceSize offset,
                                           VkDeviceSize size, std::uint32_t value) {
    fills.push_back({buffer, offset, size, value});
}
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier(VkCommandBuffer, VkPipelineStageFlags,
    VkPipelineStageFlags, VkDependencyFlags, std::uint32_t, const VkMemoryBarrier*,
    std::uint32_t, const VkBufferMemoryBarrier*, std::uint32_t count, const VkImageMemoryBarrier* barriers) {
    for (std::uint32_t i = 0; i < count; ++i) imageBarriers.push_back(barriers[i]);
}
VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage(VkCommandBuffer cmd, VkBuffer buffer, VkImage image,
    VkImageLayout layout, std::uint32_t count, const VkBufferImageCopy* regions) {
    copies.push_back({cmd, buffer, image, layout, count, regions});
}
}
namespace mgfx::nature {
#include "record_bake.inc"
}

namespace {
void requireSamePlan(const detail::BakePlan& a, const detail::BakePlan& b) {
    require(a.extent == b.extent && a.mipCount == b.mipCount && a.chainPixels == b.chainPixels &&
            a.scratchBytes == b.scratchBytes, "count changed plan metadata");
    for (std::size_t channel = 0; channel < a.copies.size(); ++channel) {
        for (std::size_t mip = 0; mip < a.copies[channel].size(); ++mip) {
            const auto& x = a.copies[channel][mip];
            const auto& y = b.copies[channel][mip];
            require(x.bufferOffset == y.bufferOffset && x.bufferRowLength == y.bufferRowLength &&
                    x.bufferImageHeight == y.bufferImageHeight &&
                    x.imageSubresource.aspectMask == y.imageSubresource.aspectMask &&
                    x.imageSubresource.mipLevel == y.imageSubresource.mipLevel &&
                    x.imageSubresource.baseArrayLayer == y.imageSubresource.baseArrayLayer &&
                    x.imageSubresource.layerCount == y.imageSubresource.layerCount &&
                    x.imageOffset.x == y.imageOffset.x && x.imageOffset.y == y.imageOffset.y &&
                    x.imageOffset.z == y.imageOffset.z && x.imageExtent.width == y.imageExtent.width &&
                    x.imageExtent.height == y.imageExtent.height && x.imageExtent.depth == y.imageExtent.depth,
                    "count changed copy regions");
        }
    }
}

void checkPlan(std::uint32_t extent, std::uint32_t mipCount) {
    const std::uint64_t n = extent;
    const std::uint64_t chain = (4 * n * n - 1) / 3;
    const auto footprint = materialBakeFootprint(extent);
    require(footprint.outputBytes == 12 * chain && footprint.scratchBytes == 28 * chain + 257 * 4 &&
            footprint.totalBytes == footprint.outputBytes + footprint.scratchBytes, "footprint");
    const std::uint64_t outputBytes = 12 * chain;
    const std::uint64_t scratchBytes = 28 * chain + 257 * 4;
    auto plan = detail::makeBakePlan(extent, scratchBytes + outputBytes);
    require(plan.extent == extent && plan.mipCount == mipCount && plan.chainPixels == chain &&
            plan.scratchBytes == footprint.scratchBytes, "plan metadata");
    for (std::size_t count : {1u, 2u, 4u}) {
        const auto budget = scratchBytes + count * outputBytes;
        const auto explicitPlan = detail::makeBakePlan(extent, budget, count);
        requireSamePlan(plan, explicitPlan);
        bool rejected = false;
        try { (void)detail::makeBakePlan(extent, budget - 1, count); }
        catch (const std::runtime_error&) { rejected = true; }
        require(rejected, "aggregate one byte short budget accepted");
        rejected = false;
        try { (void)detail::makeBakePlan(extent, scratchBytes - 1, count); }
        catch (const std::runtime_error&) { rejected = true; }
        require(rejected, "below scratch budget accepted");
    }
    const std::uint64_t overflowCount = std::numeric_limits<std::uint64_t>::max() / outputBytes + 1;
    if (overflowCount <= std::numeric_limits<std::size_t>::max()) {
        bool rejected = false;
        try { (void)detail::makeBakePlan(extent, UINT64_MAX, static_cast<std::size_t>(overflowCount)); }
        catch (const std::runtime_error&) { rejected = true; }
        require(rejected, "overflowing aggregate count accepted");
    }
    std::uint64_t end = 0;
    for (std::uint32_t channel = 0; channel < 3; ++channel) {
        for (std::uint32_t mip = 0; mip < mipCount; ++mip) {
            const std::uint64_t edge = n >> mip;
            const auto& copy = plan.copies[channel][mip];
            const std::uint64_t expected = 4 * (channel * chain + 4 * (n * n - edge * edge) / 3);
            require(copy.bufferOffset == expected, "copy offset");
            require(copy.bufferOffset == end, "copy payload overlap or gap");
            end = copy.bufferOffset + 4 * edge * edge;
            require(copy.bufferRowLength == 0 && copy.bufferImageHeight == 0, "copy buffer packing");
            require(copy.imageSubresource.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT &&
                    copy.imageSubresource.mipLevel == mip && copy.imageSubresource.baseArrayLayer == 0 &&
                    copy.imageSubresource.layerCount == 1, "mip subresource");
            require(copy.imageOffset.x == 0 && copy.imageOffset.y == 0 && copy.imageOffset.z == 0,
                    "image offset");
            require(copy.imageExtent.width == edge && copy.imageExtent.height == edge &&
                    copy.imageExtent.depth == 1, "image extent");
        }
    }
    require(end == footprint.outputBytes, "incomplete output payload coverage");
}

void checkRecording(std::uint32_t extent, MaterialFamily family) {
    auto plan = detail::makeBakePlan(extent, std::numeric_limits<std::uint64_t>::max());
    // Poison spare entries to ensure they cannot be consumed by the copy count.
    for (auto& chain : plan.copies)
        for (std::size_t i = plan.mipCount; i < chain.size(); ++i) chain[i].bufferOffset = UINT64_MAX;
    const bool foliage = family != MaterialFamily::Soil;
    SurfaceMaterialRecipe recipe;
    recipe.family = family; recipe.seed = 17; recipe.brickAspect = 2.5f;
    recipe.petrify = 0.2f; recipe.corrosion = 0.3f; recipe.damageUvX = 0.4f; recipe.damageUvY = 0.6f; recipe.wetness = 0.75f;
    const auto requested = materialGeneratePush(recipe, extent);
    BakeProgram program{handle<VkDescriptorSet>(0x30), std::make_unique<mgfx::vk::Pipeline>()};
    const auto cmd = handle<VkCommandBuffer>(0x40);
    const auto scratch = handle<VkBuffer>(0x50);
    SurfaceMaterialImages output{std::make_shared<mgfx::vk::Image>(handle<VkImage>(0x60)),
                                 std::make_shared<mgfx::vk::Image>(handle<VkImage>(0x70)),
                                 std::make_shared<mgfx::vk::Image>(handle<VkImage>(0x80))};
    copies.clear(); fills.clear(); dispatches.clear(); pushes.clear(); imageBarriers.clear();
    pipelines = descriptorSets = 0;
    recordBake(cmd, program, scratch, recipe, requested, plan, output);
    require(pipelines == 1 && descriptorSets == 1, "binding counts");
    require(copies.size() == 3 && imageBarriers.size() == 6, "copy and image barrier counts");
    const VkImage images[] = {output.albedo->handle(), output.normalMean->handle(), output.mrao->handle()};
    for (unsigned channel = 0; channel < 3; ++channel) {
        const auto& copy = copies[channel];
        require(copy.cmd == cmd && copy.buffer == scratch && copy.image == images[channel] &&
                copy.layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && copy.count == plan.mipCount &&
                copy.regions == plan.copies[channel].data(), "recorded copy arguments");
        const auto& before = imageBarriers[channel * 2];
        const auto& after = imageBarriers[channel * 2 + 1];
        require(before.image == images[channel] && before.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED &&
                before.newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
                after.image == images[channel] && after.oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
                after.newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
                before.subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT &&
                before.subresourceRange.baseMipLevel == 0 && before.subresourceRange.levelCount == plan.mipCount &&
                before.subresourceRange.baseArrayLayer == 0 && before.subresourceRange.layerCount == 1,
                "image transitions");
    }
    const unsigned operations = foliage ? 3 : 1;
    require(pushes.size() == plan.mipCount * operations && dispatches.size() == pushes.size() &&
            fills.size() == (foliage ? plan.mipCount : 0), "operation counts");
    for (std::uint32_t mip = 0; mip < plan.mipCount; ++mip) {
        const std::uint32_t edge = extent >> mip;
        const std::uint32_t current = 4 * (extent * extent - edge * edge) / 3;
        const std::uint32_t prevEdge = mip ? edge * 2 : extent;
        const std::uint32_t previous = 4 * (extent * extent - prevEdge * prevEdge) / 3;
        for (unsigned op = 0; op < operations; ++op) {
            const auto& push = pushes[mip * operations + op];
            const auto& dispatch = dispatches[mip * operations + op];
            require(push.size == edge && push.seed == requested.seed && push.family == requested.family &&
                    push.tileMeters == requested.tileMeters && push.grainMeters == requested.grainMeters &&
                    push.hue == requested.hue && push.chainPixels == plan.chainPixels &&
                    push.previousOffset == previous && push.currentOffset == current &&
                    push.baseLevel == (mip == 0 ? 1u : 0u) && push.operation == op &&
                    push.baseExtent == extent && push.generatorVersion == recipe.generatorVersion &&
                    push.brickAspect == recipe.brickAspect && push.petrify == recipe.petrify &&
                    push.corrosion == recipe.corrosion && push.damageUvX == recipe.damageUvX &&
                    push.damageUvY == recipe.damageUvY && push.wetness == recipe.wetness, "push values");
            const auto groups = op == 2 && mip == 0 ? 1u : (edge + 7) / 8;
            require(dispatch.x == groups && dispatch.y == groups && dispatch.z == 1, "dispatch dimensions");
        }
        if (foliage) {
            const auto& fill = fills[mip];
            require(fill.buffer == scratch && fill.offset == 7ull * plan.chainPixels * 4 &&
                    fill.size == 256 * 4 && fill.value == 0, "histogram fill");
        }
    }
}
}
int main() {
    for (auto extent : {0u, 1u, 256u, 513u, 2048u, UINT32_MAX}) {
        bool rejected = false;
        try { (void)mgfx::nature::detail::makeBakePlan(extent, UINT64_MAX); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "unsupported extent accepted");
        for (std::size_t count : {1u, 2u, 4u}) {
            rejected = false;
            try { (void)mgfx::nature::detail::makeBakePlan(extent, UINT64_MAX, count); }
            catch (const std::invalid_argument&) { rejected = true; }
            require(rejected, "unsupported extent accepted");
        }
    }
    checkPlan(512, 10); checkPlan(1024, 11);
    for (auto extent : {512u, 1024u})
        for (auto family : {MaterialFamily::Soil, MaterialFamily::FoliageCard, MaterialFamily::BankFoliageCard})
            checkRecording(extent, family);
    std::cout << "bake plan and recording checks passed\n";
}
