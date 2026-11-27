// Real fixed-function blending + production GLSL coverage/background helpers.
// No display/XR session is needed. Test waits are intentionally outside runtime.
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Pipeline.h"
#include <glm/gtc/packing.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
constexpr unsigned kWidth = 10;
using Pixel = std::array<float, 4>;
struct Input { Pixel color; float cutoff = -1.0f; };

struct Commands {
    mgfx::vk::Device& device;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer buffer = VK_NULL_HANDLE;
    explicit Commands(mgfx::vk::Device& dev) : device(dev) {
        VkCommandPoolCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        ci.queueFamilyIndex = device.queueFamilies().graphics;
        VK_CHECK(vkCreateCommandPool(device.logical(), &ci, nullptr, &pool));
        VkCommandBufferAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool = pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        const auto result = vkAllocateCommandBuffers(device.logical(), &ai, &buffer);
        if (result != VK_SUCCESS) {
            vkDestroyCommandPool(device.logical(), pool, nullptr);
            pool = VK_NULL_HANDLE;
            throw std::runtime_error("command allocation failed");
        }
    }
    ~Commands() { if (pool) vkDestroyCommandPool(device.logical(), pool, nullptr); }
    void submitAndWait() {
        VK_CHECK(vkEndCommandBuffer(buffer));
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &buffer;
        VK_CHECK(vkQueueSubmit(device.graphicsQueue(), 1, &si, VK_NULL_HANDLE));
        VK_CHECK(vkQueueWaitIdle(device.graphicsQueue()));
    }
};

struct Descriptor {
    VkDevice device;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    explicit Descriptor(VkDevice dev) : device(dev) {}
    ~Descriptor() {
        if (pool) vkDestroyDescriptorPool(device, pool, nullptr);
        if (layout) vkDestroyDescriptorSetLayout(device, layout, nullptr);
    }
};

void imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageLayout oldLayout,
                  VkImageLayout newLayout, VkPipelineStageFlags srcStage,
                  VkAccessFlags srcAccess, VkPipelineStageFlags dstStage,
                  VkAccessFlags dstAccess) {
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcAccessMask = srcAccess;
    barrier.dstAccessMask = dstAccess;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void beginTarget(VkCommandBuffer cmd, const mgfx::vk::Image& target) {
    imageBarrier(cmd, target.handle(), VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
        0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    VkRenderingAttachmentInfo att{};
    att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    att.imageView = target.view();
    att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri{};
    ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    ri.renderArea.extent = {kWidth, 1};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &att;
    vkCmdBeginRendering(cmd, &ri);
    mgfx::vk::Pipeline::setViewportAndScissor(cmd, {kWidth, 1});
}

void expectPixel(const std::uint16_t* raw, unsigned index, const Pixel& expected,
                 const char* phase) {
    for (unsigned c = 0; c < 4; ++c) {
        const float actual = glm::unpackHalf1x16(raw[index * 4 + c]);
        if (!std::isfinite(actual) || std::fabs(actual - expected[c]) > 0.002f) {
            throw std::runtime_error(std::string(phase) + " case " + std::to_string(index)
                + " channel " + std::to_string(c) + ": expected "
                + std::to_string(expected[c]) + ", got " + std::to_string(actual));
        }
    }
}
} // namespace

int main() {
    try {
        using namespace mgfx::vk;
        Context::CreateInfo ci;
        ci.appName = "SceneCoverageContract";
        ci.nativeSurfaceMode = NativeSurfaceMode::None;
        Context ctx(ci);
        std::cout << "GPU: " << ctx.device().deviceName()
                  << "; validation=" << ctx.instance().validationEnabled() << '\n';
        constexpr VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT;
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(ctx.device().physical(), format, &properties);
        if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT)) {
            std::cout << "SKIP: RGBA16F attachment blending unavailable\n";
            return 77;
        }
        Image::CreateInfo ii;
        ii.width = kWidth;
        ii.format = format;
        ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
                 | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        Image scene(ctx, ii), composed(ctx, ii);
        Buffer readback(ctx, kWidth * 8 * 2, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        BufferLocation::HostVisible);
        Descriptor descriptors(ctx.device().logical());
        const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                   1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo li{};
        li.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        li.bindingCount = 1;
        li.pBindings = &binding;
        VK_CHECK(vkCreateDescriptorSetLayout(descriptors.device, &li, nullptr, &descriptors.layout));
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
        VkDescriptorPoolCreateInfo pi{};
        pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pi.maxSets = 1; pi.poolSizeCount = 1; pi.pPoolSizes = &size;
        VK_CHECK(vkCreateDescriptorPool(descriptors.device, &pi, nullptr, &descriptors.pool));
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = descriptors.pool; ai.descriptorSetCount = 1;
        ai.pSetLayouts = &descriptors.layout;
        VkDescriptorSet set;
        VK_CHECK(vkAllocateDescriptorSets(descriptors.device, &ai, &set));
        const auto imageInfo = scene.descriptorInfo();
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = set; write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &imageInfo;
        vkUpdateDescriptorSets(descriptors.device, 1, &write, 0, nullptr);

        Pipeline::CreateInfo pipeline;
        pipeline.vertexShaderPath = std::string(SCENE_COVERAGE_SHADER_DIR) + "/scene_coverage.vert.spv";
        pipeline.fragmentShaderPath = std::string(SCENE_COVERAGE_SHADER_DIR) + "/scene_coverage.frag.spv";
        pipeline.vertexInput = noVertexInput();
        pipeline.colorFormat = format; pipeline.depthFormat = VK_FORMAT_UNDEFINED;
        pipeline.depthTest = false; pipeline.cullMode = VK_CULL_MODE_NONE;
        pipeline.pushConstantSize = sizeof(Input);
        pipeline.pushConstantStages = VK_SHADER_STAGE_FRAGMENT_BIT;
        Pipeline opaque(ctx, pipeline);
        VkBool32 translucent = VK_TRUE;
        const VkSpecializationMapEntry entry{0, 0, sizeof(translucent)};
        const VkSpecializationInfo spec{1, &entry, sizeof(translucent), &translucent};
        pipeline.alphaBlend = true; pipeline.accumulateAlphaCoverage = true;
        pipeline.fragmentSpecializationInfo = &spec;
        Pipeline over(ctx, pipeline);
        pipeline.accumulateAlphaCoverage = false;
        Pipeline sourceAlpha(ctx, pipeline); // Text/other non-scene over-blends.
        pipeline.alphaBlend = false; pipeline.additiveBlend = true;
        Pipeline additive(ctx, pipeline); // Bloom accumulation is independent.
        pipeline.alphaBlend = false; pipeline.accumulateAlphaCoverage = false;
        pipeline.additiveBlend = false;
        pipeline.fragmentSpecializationInfo = nullptr;
        pipeline.fragmentShaderPath = std::string(SCENE_COVERAGE_SHADER_DIR) + "/scene_background.frag.spv";
        pipeline.pushConstantSize = 0; pipeline.setLayouts = {descriptors.layout};
        Pipeline background(ctx, pipeline);

        Commands commands(ctx.device());
        const auto cmd = commands.buffer;
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        VK_CHECK(vkBeginCommandBuffer(cmd, &bi));
        beginTarget(cmd, scene);
        auto draw = [&](unsigned column, const Pipeline& p, Pixel color, float cutoff = -1.0f) {
            const VkRect2D scissor{{static_cast<int>(column), 0}, {1, 1}};
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            p.bind(cmd);
            const Input input{color, cutoff};
            vkCmdPushConstants(cmd, p.layout(), VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(input), &input);
            vkCmdDraw(cmd, 3, 1, 0, 0);
        };
        const Pixel ground{0.1f, 0.3f, 0.05f, 0.2f};
        const Pixel mist{0.4f, 0.5f, 0.6f, 0.25f};
        draw(1, opaque, ground);
        draw(2, opaque, ground); draw(2, over, mist);
        draw(3, over, mist);
        draw(4, over, mist); draw(4, over, {0.8f, 0.2f, 0.1f, 0.5f});
        draw(5, opaque, ground); draw(5, over, {8, 4, 2, 0});
        draw(6, opaque, ground, 0.5f); // rejected mask leaves the sky uncovered
        draw(7, opaque, {0.1f, 0.3f, 0.05f, 0.7f}, 0.5f);
        draw(8, opaque, ground); draw(8, sourceAlpha, mist);
        draw(9, additive, mist); draw(9, additive, mist);
        vkCmdEndRendering(cmd);
        imageBarrier(cmd, scene.handle(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        beginTarget(cmd, composed);
        background.bind(cmd);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, background.layout(),
                                0, 1, &set, 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
        auto copy = [&](const Image& image, VkImageLayout oldLayout, unsigned offset) {
            imageBarrier(cmd, image.handle(), oldLayout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
            VkBufferImageCopy region{};
            region.bufferOffset = offset;
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {kWidth, 1, 1};
            vkCmdCopyImageToBuffer(cmd, image.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   readback.handle(), 1, &region);
        };
        copy(scene, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0);
        copy(composed, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, kWidth * 8);
        VkMemoryBarrier host{};
        host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 1, &host, 0, nullptr, 0, nullptr);
        commands.submitAndWait();

        const std::array<Pixel, kWidth> expected{{
            {0, 0, 0, 0}, {0.1f, 0.3f, 0.05f, 1}, {0.175f, 0.35f, 0.1875f, 1},
            {0.1f, 0.125f, 0.15f, 0.25f}, {0.45f, 0.1625f, 0.125f, 0.625f},
            {0.1f, 0.3f, 0.05f, 1}, {0, 0, 0, 0}, {0.1f, 0.3f, 0.05f, 1},
            {0.175f, 0.35f, 0.1875f, 0.25f}, {0.8f, 1.0f, 1.2f, 0.5f}}};
        const auto* pixels = static_cast<const std::uint16_t*>(readback.mapped());
        for (unsigned i = 0; i < kWidth; ++i) {
            expectPixel(pixels, i, expected[i], "HDR coverage");
            Pixel final = expected[i];
            for (unsigned c = 0; c < 3; ++c) final[c] += (0.2f * (1u << c)) * (1.0f - final[3]);
            final[3] = 1;
            expectPixel(pixels + kWidth * 4, i, final, "background composition");
        }
        std::cout << "scene coverage GPU contract: 10 HDR + 10 composition pixels passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
