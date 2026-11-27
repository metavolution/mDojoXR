// Real Vulkan sampling of the production FXAA kernel. Test-only queue waits.
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/pbr/Tonemap.h"
#include "support/VulkanPixelFixture.h"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Pixel = std::array<float, 4>;
struct Input {
    Pixel bloomExposure{0, 0, 0, 1};
    Pixel background{0.2f, 0.4f, 0.8f, 0};
    float strength = 1, subpix = 0.75f;
    int curve = 4;
};
static_assert(sizeof(Input) == 44);
struct Case {
    std::string label;
    std::array<Pixel, 9> scene;
    Input input;
    mgfx::math::vec3 expected;
};

} // namespace
int main() {
    try {
        using namespace mgfx::vk;
        using namespace mdojo::test::gpu;
        std::vector<Case> cases;
        const Pixel flat{0.25f, 0.5f, 1.5f, 1};
        auto expected = [](const Pixel& c, const Input& input) {
            const mgfx::math::vec3 color(c[0], c[1], c[2]);
            const mgfx::math::vec3 bloom(input.bloomExposure[0], input.bloomExposure[1], input.bloomExposure[2]);
            auto mapped = mgfx::pbr::toneMap((color + bloom) * input.bloomExposure[3],
                                            static_cast<mgfx::pbr::TonemapCurve>(input.curve));
            // Host Hejl returns its baked gamma; the production shader undoes
            // it before the framebuffer's sRGB encoder (tonemap.glsl contract).
            return input.curve == 2 ? glm::pow(mapped, mgfx::math::vec3(2.2f)) : mapped;
        };
        for (int curve = 0; curve != 6; ++curve) {
            for (float exposure : {0.25f, 1.0f, 4.0f}) {
                for (float bloom : {0.0f, 0.5f}) {
                    Case c;
                    c.label = "flat curve=" + std::to_string(curve) + " exposure="
                            + std::to_string(exposure) + " bloom=" + std::to_string(bloom);
                    c.scene.fill(flat);
                    c.input.curve = curve;
                    c.input.bloomExposure = {bloom, bloom * 0.5f, bloom * 0.25f, exposure};
                    c.expected = expected(flat, c.input);
                    cases.push_back(c);
                }
            }
        }
        for (int curve = 0; curve != 6; ++curve) {
            // All resolved pixels have the same RGB, although neighbor coverage differs.
            Case c;
            c.label = "coverage-equivalent curve=" + std::to_string(curve);
            c.input.curve = curve;
            c.scene.fill(flat);
            for (auto i : {1, 3, 5, 7}) {
                c.scene[i] = {flat[0] - 0.1f, flat[1] - 0.2f, flat[2] - 0.4f, 0.5f};
            }
            c.expected = expected(flat, c.input);
            cases.push_back(c);
            c.label = "disabled curve=" + std::to_string(curve);
            c.input.strength = 0;
            c.scene.fill({8, 0, 4, 0});
            c.scene[4] = flat;
            cases.push_back(c);
        }
        for (int curve = 0; curve != 6; ++curve) {
            for (unsigned neighbor : {1u, 3u, 5u, 7u}) {
                Case c;
                c.label = "covered-background edge curve=" + std::to_string(curve)
                        + " neighbor=" + std::to_string(neighbor);
                c.input.curve = curve;
                c.input.subpix = 0;
                c.input.background = {4, 8, 12, 0};
                c.input.bloomExposure = {0.5f, 0.25f, 0.125f, 1};
                c.scene.fill(flat);
                c.scene[neighbor] = {0, 0, 0, 0};
                // A half-texel bilinear sample across the opaque/background
                // boundary must resolve to half scene + half background.
                Pixel half{};
                for (unsigned channel = 0; channel < 3; ++channel)
                    half[channel] = 0.5f * (flat[channel] + c.input.background[channel]);
                c.expected = expected(half, c.input);
                cases.push_back(c);
            }
            Case c;
            c.label = "subpixel bloom curve=" + std::to_string(curve);
            c.input.curve = curve;
            c.input.subpix = 1;
            c.input.background = {4, 8, 12, 0};
            c.input.bloomExposure = {0.5f, 0.25f, 0.125f, 1};
            c.scene.fill({0, 0, 0, 0});
            c.scene[4] = flat;
            c.expected = expected(c.input.background, c.input);
            cases.push_back(c);
        }
        // A fractional FXAA strength blends display-mapped colors, not HDR.
        // Repeat every existing behavior at intermediate strengths and outside
        // the admitted blend range to protect bypass/clamping semantics.
        const auto referenceCases = cases;
        for (const float strength : {-0.5f, 0.25f, 0.5f, 0.75f, 1.5f}) {
            for (const auto& reference : referenceCases) {
                if (reference.input.strength != 1.0f) continue;
                auto c = reference;
                c.label += " strength=" + std::to_string(strength);
                c.input.strength = strength;
                Pixel center = c.scene[4];
                for (unsigned channel = 0; channel < 3; ++channel)
                    center[channel] += (1.0f - center[3]) * c.input.background[channel];
                const auto mappedCenter = expected(center, c.input);
                c.expected = glm::mix(mappedCenter, reference.expected,
                                      glm::clamp(strength, 0.0f, 1.0f));
                cases.push_back(c);
            }
        }
        const unsigned kWidth = static_cast<unsigned>(cases.size());
        Context::CreateInfo ci;
        ci.appName = "FxaaSignalContract";
        ci.nativeSurfaceMode = NativeSurfaceMode::None;
        Context ctx(ci);
        std::cout << "GPU: " << ctx.device().deviceName() << '\n';
        constexpr VkFormat format = VK_FORMAT_R32G32B32A32_SFLOAT;
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(ctx.device().physical(), format, &props);
        constexpr auto required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT
                                | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
        if ((props.optimalTilingFeatures & required) != required) return 77;
        Image::CreateInfo ii;
        ii.format = format;
        ii.width = kWidth * 3; ii.height = 3;
        ii.addressU = ii.addressV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        Image scene(ctx, ii);
        std::vector<Pixel> pixels(kWidth * 3 * 3);
        for (unsigned i = 0; i < kWidth; ++i)
            for (unsigned y = 0; y < 3; ++y)
                for (unsigned x = 0; x < 3; ++x)
                    pixels[y * kWidth * 3 + i * 3 + x] = cases[i].scene[y * 3 + x];
        scene.uploadStaged(pixels.data(), pixels.size() * sizeof(Pixel));
        ii.width = kWidth; ii.height = 1;
        ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        Image target(ctx, ii);
        Buffer readback(ctx, kWidth * sizeof(Pixel), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        BufferLocation::HostVisible);
        Descriptor descriptors(ctx.device().logical());
        const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                   1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo li{};
        li.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        li.bindingCount = 1; li.pBindings = &binding;
        VK_CHECK(vkCreateDescriptorSetLayout(descriptors.device, &li, nullptr, &descriptors.layout));
        const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
        VkDescriptorPoolCreateInfo pi{};
        pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pi.maxSets = 1; pi.poolSizeCount = 1; pi.pPoolSizes = &poolSize;
        VK_CHECK(vkCreateDescriptorPool(descriptors.device, &pi, nullptr, &descriptors.pool));
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = descriptors.pool; ai.descriptorSetCount = 1;
        ai.pSetLayouts = &descriptors.layout;
        VkDescriptorSet set;
        VK_CHECK(vkAllocateDescriptorSets(descriptors.device, &ai, &set));
        const auto info = scene.descriptorInfo();
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = set; write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &info;
        vkUpdateDescriptorSets(descriptors.device, 1, &write, 0, nullptr);
        Pipeline::CreateInfo pci;
        pci.vertexShaderPath = std::string(FXAA_SHADER_DIR) + "/scene_coverage.vert.spv";
        pci.fragmentShaderPath = std::string(FXAA_SHADER_DIR) + "/fxaa_signal.frag.spv";
        pci.vertexInput = noVertexInput();
        pci.colorFormat = format; pci.depthFormat = VK_FORMAT_UNDEFINED;
        pci.depthTest = false; pci.cullMode = VK_CULL_MODE_NONE;
        pci.pushConstantSize = sizeof(Input); pci.pushConstantStages = VK_SHADER_STAGE_FRAGMENT_BIT;
        pci.setLayouts = {descriptors.layout};
        Pipeline pipeline(ctx, pci);
        Commands commands(ctx.device());
        const auto cmd = commands.buffer;
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        VK_CHECK(vkBeginCommandBuffer(cmd, &bi));
        beginTarget(cmd, target);
        pipeline.bind(cmd);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.layout(),
                                0, 1, &set, 0, nullptr);
        for (unsigned i = 0; i < kWidth; ++i) {
            const VkRect2D scissor{{static_cast<int>(i), 0}, {1, 1}};
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            vkCmdPushConstants(cmd, pipeline.layout(), VK_SHADER_STAGE_FRAGMENT_BIT,
                               0, sizeof(Input), &cases[i].input);
            vkCmdDraw(cmd, 3, 1, 0, 0);
        }
        vkCmdEndRendering(cmd);
        imageBarrier(cmd, target.handle(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {kWidth, 1, 1};
        vkCmdCopyImageToBuffer(cmd, target.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               readback.handle(), 1, &region);
        VkMemoryBarrier host{};
        host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 1, &host, 0, nullptr, 0, nullptr);
        commands.submitAndWait();
        const auto* output = static_cast<const Pixel*>(readback.mapped());
        unsigned failures = 0;
        for (unsigned i = 0; i < kWidth; ++i) {
            for (unsigned channel = 0; channel < 3; ++channel) {
                const float actual = output[i][channel];
                if (!std::isfinite(actual) || std::fabs(actual - cases[i].expected[channel]) > 0.0005f) {
                    std::cerr << cases[i].label << " channel " << channel << ": expected "
                              << cases[i].expected[channel] << ", got " << actual << '\n';
                    ++failures;
                    break;
                }
            }
        }
        if (failures) throw std::runtime_error(std::to_string(failures) + " FXAA cases failed");
        std::cout << "FXAA signal GPU contract: " << kWidth << " pixels passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
