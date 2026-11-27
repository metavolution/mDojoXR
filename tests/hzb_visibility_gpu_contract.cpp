// Windowless numerical contract for the actual HZB reducer and culling shader.
// Usage: hzb_visibility_gpu_contract <hzb_reduce.spv> <culling.spv>
#include "mgfx/math/Bounds.h"
#include "mgfx/pbr/CullUniformPacker.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Pipeline.h"
#include "support/VulkanPixelFixture.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mgfx::vk;
using mdojo::test::gpu::Commands;
using mdojo::test::gpu::Descriptor;

void require(bool value, const std::string& why) {
    if (!value) throw std::runtime_error(why);
}

struct ImageViews {
    VkDevice device;
    std::vector<VkImageView> views;
    explicit ImageViews(VkDevice d) : device(d) {}
    ~ImageViews() { for (auto view : views) vkDestroyImageView(device, view, nullptr); }
    void add(VkImage image, std::uint32_t level) {
        VkImageViewCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ci.image = image;
        ci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ci.format = VK_FORMAT_R32_SFLOAT;
        ci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
        VkImageView view = VK_NULL_HANDLE;
        VK_CHECK(vkCreateImageView(device, &ci, nullptr, &view));
        views.push_back(view);
    }
};

void barrier(VkCommandBuffer cmd, VkImage image, std::uint32_t first,
             std::uint32_t count, VkImageLayout oldLayout, VkImageLayout newLayout,
             VkPipelineStageFlags srcStage, VkAccessFlags srcAccess,
             VkPipelineStageFlags dstStage, VkAccessFlags dstAccess) {
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcAccessMask = srcAccess; b.dstAccessMask = dstAccess;
    b.oldLayout = oldLayout; b.newLayout = newLayout;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, first, count, 0, 1};
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

struct Layout {
    std::uint32_t width, height;
    std::size_t offset;
};

std::vector<Layout> levels(std::uint32_t width, std::uint32_t height) {
    const auto count = std::bit_width(std::max(width, height));
    std::vector<Layout> out;
    std::size_t offset = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto w = std::max(1u, width >> i), h = std::max(1u, height >> i);
        out.push_back({w, h, offset});
        offset += static_cast<std::size_t>(w) * h;
    }
    return out;
}

std::vector<float> reduceOracle(const std::vector<float>& input,
                                std::uint32_t iw, std::uint32_t ih,
                                std::uint32_t ow, std::uint32_t oh) {
    std::vector<float> result(static_cast<std::size_t>(ow) * oh, 0.0f);
    // Integer interval intersections, independent of the shader's gather or
    // stepping strategy. Overlap is essential at odd normalized bin boundaries.
    for (std::uint32_t y = 0; y < oh; ++y) for (std::uint32_t x = 0; x < ow; ++x) {
        const auto x0 = x * iw / ow, y0 = y * ih / oh;
        const auto x1 = ((x + 1) * iw + ow - 1) / ow;
        const auto y1 = ((y + 1) * ih + oh - 1) / oh;
        float maximum = 0.0f;
        for (auto iy = y0; iy < y1; ++iy) for (auto ix = x0; ix < x1; ++ix)
            maximum = std::max(maximum, input[iy * iw + ix]);
        result[y * ow + x] = maximum;
    }
    return result;
}

struct ComputeSetup {
    Descriptor descriptors;
    std::unique_ptr<Pipeline> pipeline;
    ComputeSetup(Context& ctx, const std::string& shader,
                 const std::vector<VkDescriptorSetLayoutBinding>& bindings,
                 std::uint32_t setCount, std::uint32_t pushBytes,
                 std::optional<bool> gatherReduction = std::nullopt)
        : descriptors(ctx.device().logical()) {
        auto dev = ctx.device().logical();
        VkDescriptorSetLayoutCreateInfo li{};
        li.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        li.bindingCount = static_cast<std::uint32_t>(bindings.size());
        li.pBindings = bindings.data();
        VK_CHECK(vkCreateDescriptorSetLayout(dev, &li, nullptr, &descriptors.layout));
        std::array<VkDescriptorPoolSize, 3> sizes{{
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, setCount},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, setCount},
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4u * setCount}}};
        VkDescriptorPoolCreateInfo pi{};
        pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pi.maxSets = setCount; pi.poolSizeCount = static_cast<std::uint32_t>(sizes.size());
        pi.pPoolSizes = sizes.data();
        VK_CHECK(vkCreateDescriptorPool(dev, &pi, nullptr, &descriptors.pool));
        Pipeline::ComputeCreateInfo pc{};
        pc.computeShaderPath = shader;
        pc.pushConstantSize = pushBytes;
        pc.pushConstantStages = VK_SHADER_STAGE_COMPUTE_BIT;
        pc.setLayouts = {descriptors.layout};
        // Mirror the production HZBPass specialization (constant ID 0).
        // These values live through synchronous Pipeline construction.
        const VkBool32 gather = gatherReduction.value_or(false) ? VK_TRUE : VK_FALSE;
        const VkSpecializationMapEntry entry{0, 0, sizeof(gather)};
        const VkSpecializationInfo specialization{1, &entry, sizeof(gather), &gather};
        if (gatherReduction.has_value()) pc.computeSpecializationInfo = &specialization;
        pipeline = std::make_unique<Pipeline>(ctx, pc);
    }
    std::vector<VkDescriptorSet> sets(std::uint32_t count) {
        std::vector<VkDescriptorSetLayout> layouts(count, descriptors.layout);
        std::vector<VkDescriptorSet> result(count);
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = descriptors.pool; ai.descriptorSetCount = count;
        ai.pSetLayouts = layouts.data();
        VK_CHECK(vkAllocateDescriptorSets(descriptors.device, &ai, result.data()));
        return result;
    }
};

void hostReadBarrier(VkCommandBuffer cmd) {
    VkMemoryBarrier b{}; b.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
}

std::vector<float> reduceCase(Context& ctx, ComputeSetup& setup, std::uint32_t width,
                              std::uint32_t height, std::uint32_t sentinelX, std::uint32_t sentinelY,
                              bool nonfinite = false, bool cullingPattern = false) {
    const auto chain = levels(width, height);
    const auto total = chain.back().offset + chain.back().width * chain.back().height;
    std::vector<float> input(static_cast<std::size_t>(width) * height);
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = 0.1f + static_cast<float>((i * 17u) % 37u) / 100.0f;
    input[sentinelY * width + sentinelX] = 1.0f;
    if (nonfinite) {
        require(input.size() >= 3, "nonfinite fixture requires three texels");
        input[0] = std::numeric_limits<float>::quiet_NaN();
        input[1] = std::numeric_limits<float>::infinity();
        input[2] = -std::numeric_limits<float>::infinity();
    }
    if (cullingPattern) {
        require(width == 8 && height == 8, "culling fixture requires 8x8 depth");
        // Far texels in mip-1's interior column force the culler to include
        // that column rather than trusting only two outer mip-1 corners.
        input[2 * width + 2] = 1.0f;
        input[4 * width + 2] = 1.0f;
    }

    Image::CreateInfo ci{};
    ci.width = width; ci.height = height; ci.format = VK_FORMAT_R32_SFLOAT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.minFilter = ci.magFilter = VK_FILTER_NEAREST;
    ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ci.addressU = ci.addressV = ci.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    Image source(ctx, ci);
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ci.explicitMipLevels = static_cast<std::uint32_t>(chain.size());
    Image pyramid(ctx, ci);
    ImageViews views(ctx.device().logical());
    for (std::uint32_t i = 0; i < chain.size(); ++i) views.add(pyramid.handle(), i);
    Buffer upload(ctx, input.size() * sizeof(float), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, BufferLocation::HostVisible);
    upload.write(input.data(), input.size() * sizeof(float));
    Buffer readback(ctx, total * sizeof(float), VK_BUFFER_USAGE_TRANSFER_DST_BIT, BufferLocation::HostVisible);

    auto sets = setup.sets(static_cast<std::uint32_t>(chain.size()));
    for (std::size_t i = 0; i < chain.size(); ++i) {
        VkDescriptorImageInfo in{source.sampler(), i == 0 ? source.view() : views.views[i - 1], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo out{VK_NULL_HANDLE, views.views[i], VK_IMAGE_LAYOUT_GENERAL};
        std::array<VkWriteDescriptorSet, 2> w{};
        for (auto& entry : w) { entry.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; entry.dstSet = sets[i]; entry.descriptorCount = 1; }
        w[0].dstBinding = 0; w[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[0].pImageInfo = &in;
        w[1].dstBinding = 1; w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; w[1].pImageInfo = &out;
        vkUpdateDescriptorSets(ctx.device().logical(), static_cast<std::uint32_t>(w.size()), w.data(), 0, nullptr);
    }

    Commands commands(ctx.device()); auto cmd = commands.buffer;
    VkCommandBufferBeginInfo begin{}; begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    VK_CHECK(vkBeginCommandBuffer(cmd, &begin));
    barrier(cmd, source.handle(), 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    VkBufferImageCopy copy{}; copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}; copy.imageExtent = {width, height, 1};
    vkCmdCopyBufferToImage(cmd, upload.handle(), source.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier(cmd, source.handle(), 0, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    barrier(cmd, pyramid.handle(), 0, static_cast<std::uint32_t>(chain.size()), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, setup.pipeline->handle());
    for (std::uint32_t i = 0; i < chain.size(); ++i) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, setup.pipeline->layout(), 0, 1, &sets[i], 0, nullptr);
        const std::array<float, 2> push{1.0f / chain[i].width, 1.0f / chain[i].height};
        vkCmdPushConstants(cmd, setup.pipeline->layout(), VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), push.data());
        vkCmdDispatch(cmd, (chain[i].width + 15) / 16, (chain[i].height + 15) / 16, 1);
        barrier(cmd, pyramid.handle(), i, 1, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    }
    for (std::uint32_t i = 0; i < chain.size(); ++i) {
        barrier(cmd, pyramid.handle(), i, 1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy region{}; region.bufferOffset = chain[i].offset * sizeof(float);
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1};
        region.imageExtent = {chain[i].width, chain[i].height, 1};
        vkCmdCopyImageToBuffer(cmd, pyramid.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.handle(), 1, &region);
    }
    hostReadBarrier(cmd); commands.submitAndWait();
    const auto* actual = static_cast<const float*>(readback.mapped());
    std::vector<float> expected = input;
    // Nonfinite depth cannot prove occlusion; standard-Z far is conservative.
    for (auto& v : expected) if (!std::isfinite(v)) v = 1.0f;
    for (std::size_t i = 0; i < chain.size(); ++i) {
        if (i) expected = reduceOracle(expected, chain[i-1].width, chain[i-1].height, chain[i].width, chain[i].height);
        for (std::size_t j = 0; j < expected.size(); ++j) {
            const float got = actual[chain[i].offset + j];
            const bool valid = std::isfinite(got) && got == expected[j];
            require(valid, "reducer " + std::to_string(width) + "x" + std::to_string(height) +
                    " mip " + std::to_string(i) + " texel " + std::to_string(j) +
                    " expected " + std::to_string(expected[j]) + " got " + std::to_string(got));
        }
    }
    if (width == 8 && height == 8) {
        // Conservatism must not degenerate into marking the entire mixed-depth
        // image far: at least one unaffected mip-1 bin must retain useful depth.
        const auto& mip = chain[1];
        bool hasNearBin = false;
        for (std::size_t j = 0; j < mip.width * mip.height; ++j)
            hasNearBin |= actual[mip.offset + j] < 1.0f;
        require(hasNearBin, "reducer lost all selective occlusion in a mixed-depth image");
    }
    return {actual, actual + total};
}

// Dispatch the production culler against a deliberately authored pyramid.
// The projected rectangle spans three mip-1 columns, but corner taps land in
// columns 0 and 2. Only the interior column has far depth: a false rejection
// clears instanceCount. Mip 2 contains its conservative far-depth reduction.
void consumerCase(Context& ctx, ComputeSetup& setup, bool partial,
                  const std::vector<float>* produced = nullptr) {
    constexpr std::uint32_t side = 8;
    auto chain = levels(side, side);
    if (partial) chain.resize(1);
    const auto total = chain.back().offset + chain.back().width * chain.back().height;
    std::vector<float> image(total, .1f);
    if (produced) {
        require(!partial && produced->size() == total, "invalid produced HZB pyramid");
        image = *produced;
    } else if (!partial) {
        image[chain[1].offset + 1u * 4u + 1u] = 1.f;
        image[chain[1].offset + 2u * 4u + 1u] = 1.f;
        image[chain[2].offset] = 1.f; image[chain[2].offset + 2] = 1.f;
        image[chain[3].offset] = 1.f;
    }
    Image::CreateInfo ci{}; ci.width = side; ci.height = side; ci.format = VK_FORMAT_R32_SFLOAT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.explicitMipLevels = static_cast<std::uint32_t>(chain.size());
    ci.minFilter = ci.magFilter = VK_FILTER_NEAREST; ci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ci.addressU = ci.addressV = ci.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    Image hzb(ctx, ci);
    Buffer upload(ctx, image.size()*sizeof(float), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, BufferLocation::HostVisible);
    upload.write(image.data(), image.size()*sizeof(float));
    Buffer bounds(ctx, sizeof(mgfx::math::BoundingSphere), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, BufferLocation::HostVisible);
    Buffer in(ctx, sizeof(VkDrawIndexedIndirectCommand), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, BufferLocation::HostVisible);
    Buffer out(ctx, sizeof(VkDrawIndexedIndirectCommand), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, BufferLocation::HostVisible);
    Buffer history(ctx, sizeof(std::uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, BufferLocation::HostVisible);
    const mgfx::math::BoundingSphere sphere{{-.25f, 0.f, -1.f}, .3f};
    const VkDrawIndexedIndirectCommand expected{3, 1, 0, 0, 0};
    const std::uint32_t previousVisible = 0;
    bounds.write(&sphere, sizeof(sphere)); in.write(&expected, sizeof(expected)); history.write(&previousVisible, sizeof(previousVisible));
    const auto set = setup.sets(1).front();
    std::array<VkDescriptorBufferInfo, 4> infos{{{bounds.handle(),0,VK_WHOLE_SIZE}, {out.handle(),0,VK_WHOLE_SIZE},
                                                {in.handle(),0,VK_WHOLE_SIZE}, {history.handle(),0,VK_WHOLE_SIZE}}};
    VkDescriptorImageInfo img{hzb.sampler(), hzb.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    std::array<VkWriteDescriptorSet, 5> writes{};
    for (auto& w : writes) {w.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;w.dstSet=set;w.descriptorCount=1;}
    for (std::uint32_t i=0;i<3;++i) {writes[i].dstBinding=i;writes[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;writes[i].pBufferInfo=&infos[i];}
    writes[3].dstBinding=3;writes[3].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;writes[3].pImageInfo=&img;
    writes[4].dstBinding=4;writes[4].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;writes[4].pBufferInfo=&infos[3];
    vkUpdateDescriptorSets(ctx.device().logical(),5,writes.data(),0,nullptr);
    mgfx::pbr::CullingPushConstants pc{};
    pc.proj[2][2]=0.f; pc.proj[3][2]=.5f; // fixed NDC depth, positive clip W
    for (auto& plane : pc.clipPlanes) plane = {0.f,0.f,0.f,1.f};
    pc.drawCount=1;pc.cullMode=2;pc.hzbWidth=side;pc.hzbHeight=side;
    Commands commands(ctx.device()); auto cmd=commands.buffer;
    VkCommandBufferBeginInfo bi{};bi.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;VK_CHECK(vkBeginCommandBuffer(cmd,&bi));
    barrier(cmd,hzb.handle(),0,static_cast<std::uint32_t>(chain.size()),VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,0,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT);
    std::vector<VkBufferImageCopy> regions(chain.size());
    for(std::uint32_t i=0;i<chain.size();++i){regions[i].bufferOffset=chain[i].offset*sizeof(float);
        regions[i].imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,i,0,1};regions[i].imageExtent={chain[i].width,chain[i].height,1};}
    vkCmdCopyBufferToImage(cmd,upload.handle(),hzb.handle(),VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           static_cast<std::uint32_t>(regions.size()),regions.data());
    barrier(cmd,hzb.handle(),0,static_cast<std::uint32_t>(chain.size()),VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,setup.pipeline->handle());
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,setup.pipeline->layout(),0,1,&set,0,nullptr);
    vkCmdPushConstants(cmd,setup.pipeline->layout(),VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(pc),&pc);
    vkCmdDispatch(cmd,1,1,1);hostReadBarrier(cmd);commands.submitAndWait();
    const auto* result=static_cast<const VkDrawIndexedIndirectCommand*>(out.mapped());
    const auto* resultingHistory=static_cast<const std::uint32_t*>(history.mapped());
    require(result->instanceCount==1 && *resultingHistory==1,
            partial ? "culling rejected an uncertain partial pyramid" :
            "culling skipped an interior far-depth texel and rejected a visible object");
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 3) { std::cerr << "usage: hzb_visibility_gpu_contract reducer.spv culling.spv\n"; return 1; }
    std::unique_ptr<Context> context;
    try { Context::CreateInfo ci;ci.appName="HZBVisibilityContract";ci.nativeSurfaceMode=NativeSurfaceMode::None;
          context=std::make_unique<Context>(ci); }
    catch(const std::exception& e) {std::cerr << "SKIP: no windowless Vulkan context: " << e.what() << '\n';return 77;}
    try {
        auto& ctx=*context;
        std::cout << "HZB fixture validation " << (ctx.instance().validationEnabled() ? "enabled" : "unavailable") << '\n';
        VkFormatProperties fmt{};vkGetPhysicalDeviceFormatProperties(ctx.device().physical(),VK_FORMAT_R32_SFLOAT,&fmt);
        constexpr VkFormatFeatureFlags features=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|
            VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        const auto& limits=ctx.device().properties().limits;
        if((fmt.optimalTilingFeatures&features)!=features || limits.maxPushConstantsSize<sizeof(mgfx::pbr::CullingPushConstants) ||
           limits.maxComputeWorkGroupSize[0]<64 || limits.maxComputeWorkGroupSize[1]<16 || limits.maxComputeWorkGroupInvocations<256) {
            std::cerr << "SKIP: required R32 image, compute workgroup or push-constant capability unavailable\n";return 77;
        }
        const std::vector<VkDescriptorSetLayoutBinding> reduceBindings{
            {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
        const std::vector<VkDescriptorSetLayoutBinding> cullBindings{
            {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            {4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
        ComputeSetup culler(ctx,argv[2],cullBindings,4,sizeof(mgfx::pbr::CullingPushConstants));
        consumerCase(ctx,culler,false);
        consumerCase(ctx,culler,true);
        for (bool gather : {false, true}) {
            ComputeSetup reducer(ctx,argv[1],reduceBindings,64,8,gather);
            for(const auto& c : std::array<std::array<std::uint32_t,4>,8>{{
                {{1,1,0,0}},{{5,3,2,1}},{{7,5,3,2}},{{1,7,0,3}},
                {{7,1,3,0}},{{13,7,6,3}},{{8,8,4,4}},{{5,3,4,2}}}})
                (void)reduceCase(ctx,reducer,c[0],c[1],c[2],c[3]);
            (void)reduceCase(ctx,reducer,3,3,2,2,true);
            const auto generated = reduceCase(ctx,reducer,8,8,2,2,false,true);
            consumerCase(ctx,culler,false,&generated);
            std::cout << "HZB " << (gather ? "gather" : "scalar")
                      << " reduction and produced-pyramid culling passed\n";
        }
        std::cout << "HZB production shader numerical and consumer contracts passed\n";return 0;
    } catch(const std::exception& e) {std::cerr << "FAIL: " << e.what() << '\n';return 1;}
}
