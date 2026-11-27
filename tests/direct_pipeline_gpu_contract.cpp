// Real Vulkan pipeline construction/rollback using the production pass owners.
// This is a headless compatibility contract, not a rendered-image/FPS test.
#include "MeshPass.h"
#include "SkyPass.h"
#include "TextPass.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/ViewOrchestrator.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Image.h"
#include <array>
#include <iostream>
#include <stdexcept>

namespace {
void expect(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct Layout {
    VkDevice device;
    VkDescriptorSetLayout handle;
    ~Layout() { vkDestroyDescriptorSetLayout(device, handle, nullptr); }
};
}

int main() {
    try {
        using namespace mgfx;
        vk::Context::CreateInfo ci;
        ci.appName = "DirectPipelineContract";
        ci.nativeSurfaceMode = vk::NativeSurfaceMode::None;
        vk::Context ctx(ci);
        auto& device = ctx.device();
        std::cout << "GPU: " << device.deviceName() << "; validation="
                  << ctx.instance().validationEnabled() << '\n';
        ViewOrchestrator view(&ctx);
        view.initialize();
        auto builder = vk::DescriptorSetLayoutBuilder().addBinding(
            pbr::kMaterialScalarsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
        for (const auto& slot : pbr::kMaterialTextureSlots) {
            if (slot.state == pbr::MaterialTextureSlotState::Implemented)
                builder.addBinding(slot.binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
        }
        Layout material{device.logical(), builder.build(device.logical())};
        vk::Image white(ctx, {});
        constexpr std::array<std::uint8_t, 4> pixel{255, 255, 255, 255};
        white.uploadStaged(pixel.data(), pixel.size());
        constexpr auto color = VK_FORMAT_R8G8B8A8_SRGB;
        constexpr auto replacementColor = VK_FORMAT_B8G8R8A8_SRGB;
        constexpr auto depth = VK_FORMAT_D32_SFLOAT;
        constexpr VkExtent2D extent{32, 32};
        const auto mask = device.attachmentSampleCounts(color, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, extent)
            & device.attachmentSampleCounts(replacementColor, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, extent)
            & device.attachmentSampleCounts(depth, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, extent);
        unsigned checked = 0;
        for (unsigned samples : {1u, 2u, 4u}) {
            if (!(mask & samples)) { std::cout << "unsupported samples=" << samples << '\n'; continue; }
            PresentationPathPlan path{.path = PresentationPath::DirectForward, .samples = samples};
            const auto plan = resolvePresentationPipelinePlan(path, VK_FORMAT_UNDEFINED, color, depth);
            MeshPassConfig meshConfig{};
            meshConfig.hdrFormat = plan.scene.colorFormat;
            meshConfig.depthFormat = plan.scene.depthFormat;
            meshConfig.viewSetLayout = view.layout();
            meshConfig.materialSetLayout = material.handle;
            meshConfig.translucentEnabled = true;
            meshConfig.writeNormalGBufferConstraint = false;
            meshConfig.sampleCount = plan.scene.samples;
            meshConfig.directOutput = plan.directOutput;
            MeshPass mesh(&ctx, meshConfig);
            FrameRenderPlan framePlan{};
            auto livePipeline = [&]() {
                const auto* p = mesh.meshPipelineFor(MeshPass::MeshSurfacePass::Opaque, false, framePlan);
                expect(p != nullptr, "missing opaque direct pipeline");
                return p->handle();
            };
            const auto original = livePipeline();
            expect(mesh.preparePipelineFormats(replacementColor, depth), "color refresh was ignored");
            expect(mesh.colorFormat() == color && livePipeline() == original, "preparation published early");
            mesh.discardPreparedPipelineFormats();
            expect(livePipeline() == original, "discard destroyed accepted pipeline");
            mesh.preparePipelineFormats(replacementColor, depth);
            mesh.commitPreparedPipelineFormats();
            expect(mesh.colorFormat() == replacementColor && livePipeline() != original,
                   "color refresh failed to publish complete family");
            const auto accepted = livePipeline();
            bool rejected = false;
            try { mesh.preparePipelineFormats(VK_FORMAT_R8G8B8A8_UNORM, depth); }
            catch (const std::invalid_argument&) { rejected = true; }
            mesh.commitPreparedPipelineFormats();
            expect(rejected && livePipeline() == accepted && mesh.colorFormat() == replacementColor,
                   "failed direct output-domain candidate damaged accepted pipeline");
            FrameRenderPlan gbuffer{};
            gbuffer.writeNormalGBuffer = true;
            expect(!mesh.meshPipelineFor(MeshPass::MeshSurfacePass::Opaque, false, gbuffer),
                   "direct unexpectedly built a G-buffer family");
            SkyPass sky(&ctx, {.colorFormat = plan.scene.colorFormat,
                .depthFormat = plan.scene.depthFormat, .sampleCount = plan.scene.samples,
                .viewSetLayout = view.layout(), .directOutput = plan.directOutput});
            vk::DescriptorAllocator descriptors(ctx, 1, {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}});
            TextPassConfig textConfig;
            textConfig.framesInFlight = 1;
            textConfig.colorFormat = plan.text.colorFormat;
            textConfig.depthFormat = plan.text.depthFormat;
            textConfig.sampleCount = plan.text.samples;
            textConfig.maxTextGlyphsPerFrame = 16;
            TextPass text(&ctx, &descriptors, &white, textConfig);
            text.prepare();
            text.preparePipelineFormats(replacementColor, depth);
            text.discardPreparedPipelineFormats();
            text.preparePipelineFormats(replacementColor, depth);
            text.commitPreparedPipelineFormats();
            std::vector<std::string> failures;
            text.validate(failures);
            expect(failures.empty(), "text pipeline missing after format refresh");
            ++checked;
            std::cout << "direct samples=" << samples << ": constructed mesh/sky/text; rollback passed\n";
        }
        expect(checked != 0, "no compatible attachment tuple exercised");
        std::cout << "direct_pipeline_gpu_contract: OK\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
