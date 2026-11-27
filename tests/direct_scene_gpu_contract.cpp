// Native pixels from the production direct family recorder and target owner.
#include "ScenePass.h"
#include "MeshPass.h"
#include "PostProcessPipeline.h"
#include "ShadowPass.h"
#include "TextPass.h"
#include "DirectForwardTargets.h"
#include "FrameGraphCapacity.h"
#include "vk/RenderGraph.h"
#include "mgfx/ViewOrchestrator.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include "mgfx/vk/Common.h"
#include "render/DojoEnvironment.h"
#include "render/QuestHudLayout.h"
#include "render/QuestHudDraw.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
// Resolve the narrow metric hex seams as well as the broad guide rectangle.
constexpr VkExtent2D extent{128, 80};
constexpr unsigned pixelBytes = extent.width * extent.height * 4;
void expect(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
struct Layout {
    VkDevice device;
    VkDescriptorSetLayout handle;
    ~Layout() { vkDestroyDescriptorSetLayout(device, handle, nullptr); }
};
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


unsigned encode(float linear) {
    return static_cast<unsigned>(std::lround(255 * (linear <= .0031308f
        ? linear * 12.92f : 1.055f * std::pow(linear, 1.f / 2.4f) - .055f)));
}
}

int main() {
    setenv("MGFX_FRAME_TIMING", "1", 1);
    try {
        using namespace mgfx;
        vk::Context::CreateInfo ci;
        ci.appName = "DirectSceneContract";
        ci.nativeSurfaceMode = vk::NativeSurfaceMode::None;
        vk::Context ctx(ci);
        auto& dev = ctx.device();
        std::cout << "GPU: " << dev.deviceName() << "; validation="
                  << ctx.instance().validationEnabled() << '\n';
        ViewOrchestrator viewOwner(&ctx);
        viewOwner.initialize();
        auto builder = vk::DescriptorSetLayoutBuilder().addBinding(
            pbr::kMaterialScalarsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
        for (const auto& slot : pbr::kMaterialTextureSlots)
            if (slot.state == pbr::MaterialTextureSlotState::Implemented)
                builder.addBinding(slot.binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
        Layout materialLayout{dev.logical(), builder.build(dev.logical())};
        constexpr VkFormat format = VK_FORMAT_R8G8B8A8_SRGB;
        const auto mask = dev.attachmentSampleCounts(format, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, extent)
            & dev.attachmentSampleCounts(VK_FORMAT_D32_SFLOAT, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, extent);
        unsigned checked = 0;
        for (unsigned count : {1u, 2u, 4u}) {
            if (!(mask & count)) { std::cout << "unsupported samples=" << count << '\n'; continue; }
            const auto samples = static_cast<VkSampleCountFlagBits>(count);
            // Descriptor-backed control materials coexist with the inline
            // families in this fixture; their sampler layouts still reserve
            // every material slot even when the guide itself samples none.
            vk::DescriptorAllocator pool(ctx, 32, {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 64},
                {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 512}});
            MeshPassConfig meshConfig{};
            meshConfig.hdrFormat = format;
            meshConfig.depthFormat = VK_FORMAT_D32_SFLOAT;
            meshConfig.viewSetLayout = viewOwner.layout();
            meshConfig.materialSetLayout = materialLayout.handle;
            meshConfig.translucentEnabled = true;
            meshConfig.writeNormalGBufferConstraint = false;
            meshConfig.sampleCount = samples;
            meshConfig.directOutput = true;
            meshConfig.inlineUnlitMaterials = true;
            meshConfig.analyticUnlitGuides = true;
            meshConfig.texturedUnlitMaterials = true;
            {
                auto incompatible = meshConfig;
                incompatible.inlineUnlitMaterials = false;
                bool rejectedGuideConfig = false;
                try { MeshPass invalid(&ctx, incompatible); }
                catch (const std::invalid_argument&) { rejectedGuideConfig = true; }
                expect(rejectedGuideConfig, "analytic guides require inline materials");
            }
            MeshPass mesh(&ctx, meshConfig);
            expect(mesh.translucentUnlitPipelinesAvailable(),
                   "direct MeshPass did not build TranslucentUnlit pipelines");
            expect(mesh.analyticUnlitGuidesAvailable(),
                   "direct MeshPass did not build the analytic guide pipelines");
            {
                FrameRenderPlan tuPlan{};
                for (bool doubleSided : {false, true}) {
                    const auto* guidePipe = mesh.meshPipelineFor(
                        MeshPass::MeshSurfacePass::Opaque, doubleSided, tuPlan, false,
                        MaterialExecutionClass::OpaqueUnlitGuide);
                    const auto* ordinaryPipe = mesh.meshPipelineFor(
                        MeshPass::MeshSurfacePass::Opaque, doubleSided, tuPlan, false,
                        MaterialExecutionClass::OpaqueUnlit);
                    expect(guidePipe && ordinaryPipe && guidePipe->handle() != VK_NULL_HANDLE &&
                               guidePipe->handle() != ordinaryPipe->handle() &&
                               guidePipe->layout() == mesh.sharedPipelineLayout(),
                           "guide pipeline missing or does not share the mesh layout");
                    expect(!mesh.meshPipelineFor(MeshPass::MeshSurfacePass::Opaque,
                                doubleSided, tuPlan, true, MaterialExecutionClass::OpaqueUnlitGuide) &&
                               !mesh.meshPipelineFor(MeshPass::MeshSurfacePass::Translucent,
                                doubleSided, tuPlan, false, MaterialExecutionClass::OpaqueUnlitGuide),
                           "guide pipeline must reject unsupported draw modes");
                    const auto* tuPipe = mesh.meshPipelineFor(
                        MeshPass::MeshSurfacePass::Translucent, doubleSided, tuPlan, false,
                        MaterialExecutionClass::TranslucentUnlit);
                    const auto* coreTranslucentPipe = mesh.meshPipelineFor(
                        MeshPass::MeshSurfacePass::Translucent, doubleSided, tuPlan, false,
                        MaterialExecutionClass::CorePbr);
                    expect(tuPipe && coreTranslucentPipe && tuPipe->handle() != VK_NULL_HANDLE &&
                               tuPipe->handle() != coreTranslucentPipe->handle() &&
                               tuPipe->layout() == mesh.sharedPipelineLayout() &&
                               coreTranslucentPipe->layout() == mesh.sharedPipelineLayout(),
                           "translucent pipeline family missing or has incompatible layout");
                    expect(!mesh.meshPipelineFor(MeshPass::MeshSurfacePass::Translucent,
                                doubleSided, tuPlan, true, MaterialExecutionClass::TranslucentUnlit),
                           "compact translucent draw must not use the full-instance pipeline");
                }
                tuPlan.writeNormalGBuffer = true;
                expect(!mesh.meshPipelineFor(MeshPass::MeshSurfacePass::Opaque, false,
                                             tuPlan, false, MaterialExecutionClass::OpaqueUnlitGuide),
                       "guide pipeline must reject a normal-G-buffer plan");
                expect(!mesh.meshPipelineFor(MeshPass::MeshSurfacePass::Translucent, false,
                                             tuPlan, false, MaterialExecutionClass::TranslucentUnlit),
                       "direct output must not expose an unsupported normal-G-buffer pipeline");
            }
            // Match Engine's cold construction: material specialization is
            // fixed only after the matching mesh pipelines have been built.
            MaterialLibrary materials(&ctx, &pool,
                {.maxMaterials = 4, .materialSetLayout = materialLayout.handle,
                 .opaqueUnlitEnabled = mesh.opaqueUnlitPipelinesAvailable(),
                 .translucentUnlitEnabled = mesh.translucentUnlitPipelinesAvailable(),
                 .analyticUnlitGuidesEnabled = mesh.analyticUnlitGuidesAvailable(),
                 .texturedUnlitEnabled = mesh.texturedUnlitPipelinesAvailable()});
            pbr::Material translucentMaterial{};
            translucentMaterial.unlit = true;
            translucentMaterial.alphaMode = pbr::AlphaMode::Blend;
            const auto translucentHandle = materials.createMaterial(translucentMaterial);
            expect(materials.get(translucentHandle).executionClass ==
                       MaterialExecutionClass::TranslucentUnlit,
                   "prepared translucent unlit material did not adopt its pipeline family");
            pbr::Material guideMaterial{};
            guideMaterial.unlit = true;
            guideMaterial.analyticUnlitGuides = true;
            guideMaterial.doubleSided = true;
            guideMaterial.baseColorFactor = {0.015f, 0.015f, 0.015f, 1.0f};
            guideMaterial.emissiveFactor = {1.0f, 0.05f, 0.05f};
            const auto guideHandle = materials.createMaterial(guideMaterial);
            expect(materials.get(guideHandle).executionClass ==
                       MaterialExecutionClass::OpaqueUnlitGuide,
                   "prepared guide material did not adopt its pipeline family");
            std::array<std::unique_ptr<vk::Buffer>, 1> lights;
            lights[0] = std::make_unique<vk::Buffer>(ctx, sizeof(pbr::LightsBlock),
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, vk::BufferLocation::HostVisible);
            ScenePass scene({.context = &ctx, .descriptors = &pool, .framesInFlight = 1,
                .maxCullingDrawsPerFrame = 0, .viewSetLayout = viewOwner.layout(),
                .colorFormat = format, .depthFormat = VK_FORMAT_D32_SFLOAT,
                .samples = samples, .directOutput = true, .lightsBuffers = lights,
                .meshPass = &mesh, .materials = &materials});
            scene.prepare(extent.width, extent.height);
            // Discarding a prepared SkyPass, or rejecting its output domain,
            // cannot alter the accepted recorder exercised below.
            scene.preparePipelineFormats(VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_D32_SFLOAT);
            scene.discardPreparedPipelineFormats();
            bool rejected = false;
            try { scene.preparePipelineFormats(VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT); }
            catch (const std::invalid_argument&) { rejected = true; }
            scene.commitPreparedPipelineFormats();
            expect(rejected, "invalid direct sky output domain accepted");
            vk::Image white(ctx, {});
            const std::array<std::uint8_t, 4> whitePixel{255, 255, 255, 255};
            white.uploadStaged(whitePixel.data(), whitePixel.size());
            vk::Image::CreateInfo tileInfo;
            tileInfo.width = tileInfo.height = 2;
            vk::Image tile(ctx, tileInfo);
            const std::array<std::uint8_t, 16> tileBytes{
                32, 96, 192, 255, 192, 64, 32, 255,
                128, 192, 64, 255, 64, 32, 128, 255};
            tile.uploadStaged(tileBytes.data(), tileBytes.size());
            pbr::Material texturedMaterial{};
            texturedMaterial.unlit = true;
            texturedMaterial.doubleSided = true;
            texturedMaterial.emissiveFactor = {0.01f, 0.03f, 0.02f};
            const auto texturedHandle = materials.createMaterial(texturedMaterial, &tile);
            expect(materials.get(texturedHandle).executionClass == MaterialExecutionClass::OpaqueUnlitTextured,
                   "albedo-only unlit did not enter the dedicated family");
            MaterialTextureInputs textureInputs{};
            textureInputs.albedo = &tile;
            expect(MaterialLibrary::classifyMaterialExecution(texturedMaterial, textureInputs, true, true, true)
                       == MaterialExecutionClass::CorePbr, "disabled textured capability changed legacy admission");
            textureInputs.normal = &tile;
            expect(MaterialLibrary::classifyMaterialExecution(texturedMaterial, textureInputs, true, true, true, true)
                       == MaterialExecutionClass::CorePbr, "auxiliary texture entered albedo-only family");
            materials.beginFrame(0, 0);
            TextPassConfig textConfig;
            textConfig.framesInFlight = 1;
            // Three full 127-character HUD lines, each drawn with a shadow across both XR eyes.
            textConfig.maxTextGlyphsPerFrame = 2 * 2 * 3 * 127;
            textConfig.colorFormat = format;
            textConfig.depthFormat = VK_FORMAT_D32_SFLOAT;
            textConfig.sampleCount = samples;
            TextPass text(&ctx, &pool, &white, textConfig);
            text.prepare();
            text.setFontFromFile(DIRECT_SCENE_FONT, 24, 256);
            {
                const auto* original = text.font();
                expect(original != nullptr, "initial text atlas was not loaded");
                bool rejected = false;
                try { text.setFont(std::span<const std::byte>{}, 24, 256); }
                catch (const std::invalid_argument&) { rejected = true; }
                expect(rejected && text.font() == original && text.font()->pixelHeight() == 24.0f,
                       "failed font candidate replaced the accepted atlas");
                text.setFontFromFile(DIRECT_SCENE_FONT, 20, 256);
                expect(text.font() != nullptr && text.font()->pixelHeight() == 20.0f,
                       "font replacement did not publish the new atlas");
            }
            {
                // Exercise fitting with real baked glyph metrics, including
                // the SDF quad padding used by TextPass.
                const auto* font = text.font();
                expect(font != nullptr, "HUD font was not loaded");
                const std::string longLabel(120, 'W');
                auto bounds = font->horizontalBounds(longLabel);
                bounds.left /= font->pixelHeight();
                bounds.right /= font->pixelHeight();
                mdojo::QuestHudLine line;
                const auto fit = mdojo::questHudPlacement(line, 1680, 1760, bounds);
                expect(bounds.hasInk && fit.size > 0.0f && fit.size < line.size &&
                           fit.x + bounds.left * fit.size >= 34.0f - 0.01f &&
                           fit.x + bounds.right * fit.size + fit.shadowOffset <= 1646.0f + 0.01f,
                       "real font glyph quads must fit both HUD margins");
            }
            DirectForwardTargets targets(ctx, 1);
            targets.prepareTargetsIfNeeded({.extent = extent, .colorFormat = format,
                .depthFormat = VK_FORMAT_D32_SFLOAT, .samples = samples});
            targets.commitPreparedTargets();
            // The general-shader control statically declares joint and shadow
            // descriptors even when its unlit branch never reads them.
            ShadowPassConfig stubConfig;
            stubConfig.framesInFlight = 1;
            stubConfig.shadowsEnabled = false;
            ShadowPass shadowStub(&ctx, stubConfig);
            shadowStub.initialize(viewOwner.layout(), materialLayout.handle);
            vk::Buffer jointStub(ctx, sizeof(math::mat4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                 vk::BufferLocation::HostVisible);
            const math::mat4 jointIdentity(1);
            jointStub.write(&jointIdentity, sizeof(jointIdentity));
            std::array<std::unique_ptr<vk::Image>, 2> outputs;
            std::array<std::unique_ptr<vk::Buffer>, 2> views;
            std::array<FrameViewNames, 2> names;
            std::array<FrameViewContext, 2> family;
            vk::Buffer atmosphere(ctx, sizeof(pbr::AtmosphereBlock), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                  vk::BufferLocation::HostVisible);
            const std::array<math::vec4, 4> atmos{{{.5f, .25f, .125f, .5f},
                {.5f, .25f, .125f, 0}, {0, 0, 0, 0}, {.5f, .25f, .125f, 0}}};
            static_assert(sizeof(atmos) == sizeof(pbr::AtmosphereBlock));
            atmosphere.write(atmos.data(), sizeof(atmos));
            for (unsigned eye = 0; eye < 2; ++eye) {
                vk::Image::CreateInfo imageInfo;
                imageInfo.width = extent.width; imageInfo.height = extent.height;
                imageInfo.format = format;
                imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                imageInfo.createSampler = false;
                outputs[eye] = std::make_unique<vk::Image>(ctx, imageInfo);
                views[eye] = std::make_unique<vk::Buffer>(ctx, sizeof(pbr::ViewBlock),
                    VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::BufferLocation::HostVisible);
                names[eye].init(eye == 0 ? "Left_" : "Right_");
                auto& v = family[eye];
                v.eyeIndex = eye; v.resourceViewSlot = eye; v.viewCount = 2; v.useXR = true;
                v.names = &names[eye]; v.extent = extent;
                v.targetImage = outputs[eye]->handle(); v.targetImageView = outputs[eye]->view();
                v.sceneTargets = targets.sceneTargets({0, eye}, v);
                v.viewSet = pool.allocate(viewOwner.layout());
                const std::array<VkDescriptorBufferInfo, 2> infos{{
                    {atmosphere.handle(), 0, sizeof(pbr::AtmosphereBlock)},
                    {views[eye]->handle(), 0, sizeof(pbr::ViewBlock)}}};
                std::array<VkWriteDescriptorSet, 2> writes{};
                for (unsigned i = 0; i < 2; ++i) {
                    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                    writes[i].dstSet = v.viewSet; writes[i].dstBinding = i == 0 ? 0 : 2;
                    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
                    writes[i].descriptorCount = 1; writes[i].pBufferInfo = &infos[i];
                }
                vkUpdateDescriptorSets(dev.logical(), 2, writes.data(), 0, nullptr);
                std::array<VkDescriptorImageInfo, 3> shadowInfos;
                shadowInfos.fill({shadowStub.sampler(), shadowStub.depthStubView(),
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
                const VkDescriptorBufferInfo jointInfo{jointStub.handle(), 0, sizeof(math::mat4)};
                std::array<VkWriteDescriptorSet, 2> fallbackWrites{};
                fallbackWrites[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr,
                    v.viewSet, 3, 0, 3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    shadowInfos.data(), nullptr, nullptr};
                fallbackWrites[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr,
                    v.viewSet, 8, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                    nullptr, &jointInfo, nullptr};
                vkUpdateDescriptorSets(dev.logical(), 2, fallbackWrites.data(), 0, nullptr);
            }
            FrameRenderPlan plan{};
            FrameDrawIndex index(8, 0);
            vk::FrameContext frame{};
            frame.frameIndex = 0;
            if (count == 1) {
                // Exercise a populated composite culling slot, including the
                // per-view HZB seal. A direct generation has no culling slots.
                vk::DescriptorAllocator compositePool(ctx, 48, {
                    {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 96},
                    {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 64},
                    {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 256}});
                PostProcessPipeline::Config postConfig{};
                postConfig.framesInFlight = 1;
                postConfig.quality = RenderQuality::basic();
                postConfig.presentationColorFormat = format;
                postConfig.presentationDepthFormat = VK_FORMAT_D32_SFLOAT;
                postConfig.blackStubHDR = &white;
                postConfig.hzbDepthRequired = true;
                postConfig.postProcess.autoExposureEnabled = false;
                std::uint64_t opaqueLiveBytes = 0;
                std::uint64_t opaquePeakBytes = 0;
                PostProcessPipeline compositePost(
                    &ctx, &compositePool, postConfig, opaqueLiveBytes, opaquePeakBytes);
                compositePost.initialize(extent, {views[0].get(), views[1].get()}, {&atmosphere});
                const auto postTargets = compositePost.sceneTargets({0, 0}, false);

                auto compositeConfig = meshConfig;
                compositeConfig.hdrFormat = postTargets.colorFormat;
                compositeConfig.depthFormat = postTargets.depthFormat;
                compositeConfig.directOutput = false;
                compositeConfig.inlineUnlitMaterials = false;
                compositeConfig.analyticUnlitGuides = false;
                compositeConfig.texturedUnlitMaterials = false;
                compositeConfig.translucentEnabled = false;
                // Stage 3 consumes clustered lights; keep the real light lane
                // active while checking scene/HZB/culling admission ordering.
                compositeConfig.fullDirectLighting = true;
                MeshPass compositeMesh(&ctx, compositeConfig);
                ScenePass compositeScene({.context = &ctx, .descriptors = &compositePool,
                    .framesInFlight = 1, .maxCullingDrawsPerFrame = 2,
                    .viewSetLayout = viewOwner.layout(),
                    .colorFormat = postTargets.colorFormat,
                    .depthFormat = postTargets.depthFormat, .samples = samples,
                    .directOutput = false, .velocityBufferRequired = false,
                    .lightsBuffers = lights,
                    .meshPass = &compositeMesh, .materials = &materials});
                compositeScene.prepare(extent.width, extent.height);
                expect(compositeScene.lightCullingPass()->isActive(),
                       "composite fixture did not enable clustered light culling");

                auto view = family[0];
                view.sceneTargets = postTargets;
                view.targetGeneration = compositePost.targetGeneration();

                std::array<Drawable::Item, 2> items{};
                for (auto& item : items) {
                    item.bounds.radius = 1.0f;
                    item.indexCount = 3;
                }
                FrameDrawIndex cullIndex(2, 2);
                cullIndex.rebuild(items, 2);
                expect(cullIndex.genericCullingIndices().size() == items.size(),
                       "fixture did not admit generic culling items");
                const auto unrelated = items;
                const std::array<std::span<const Drawable::Item>, 2> wrongSpans{
                    std::span<const Drawable::Item>(items).first(1), unrelated};
                FrameRenderPlan cullPlan{};
                cullPlan.hasOpaqueMeshDraws = true;
                cullPlan.hasGenericCullingDraws = true;

                auto registerView = [&](vk::RenderGraph& graph) {
                    (void)compositeScene.registerPasses(graph, frame, view, cullPlan, nullptr,
                                                        &compositePost, items, cullIndex, extent, {});
                };
                compositeScene.prepareFrame(0, items, cullIndex);
                // Composite registration runs preflightPasses and post-process
                // owner admission before declaring HDR targets or sealing HZB
                // and culling state. A valid retry in the same frame observes
                // those owners intact.
                for (unsigned badCase = 0; badCase < 10; ++badCase) {
                    auto badView = view;
                    VkExtent2D badExtent = extent;
                    PostProcessPipeline* candidatePost = &compositePost;
                    const char* expectedError = nullptr;
                    if (badCase == 0) {
                        badView.sceneTargets.colorFormat = VK_FORMAT_UNDEFINED;
                        expectedError = "ScenePass: incompatible scene target snapshot";
                    } else if (badCase == 1) {
                        badView.cullingViewIndex = 1;
                        expectedError = "ScenePass: culling and resource views must agree";
                    } else if (badCase == 2) {
                        --badExtent.width;
                        expectedError = "ScenePass: incompatible scene target snapshot";
                    } else if (badCase == 3) {
                        badView.zNear = 0.0f;
                        expectedError = "ScenePass: cluster depth mapping cannot represent view clip range";
                    } else if (badCase == 9) {
                        candidatePost = nullptr;
                        expectedError = "ScenePass: composite targets require a post-process owner";
                    } else {
                        expectedError = "ScenePass: incompatible scene target snapshot";
                        switch (badCase) {
                        case 4: ++badView.sceneTargets.key.frameSlot; break;
                        case 5: ++badView.sceneTargets.key.viewSlot; break;
                        case 6: badView.sceneTargets.samples = VK_SAMPLE_COUNT_4_BIT; break;
                        case 7: badView.sceneTargets.colorResolve.image = badView.sceneTargets.color.image; break;
                        case 8: badView.sceneTargets.depth.view = VK_NULL_HANDLE; break;
                        }
                    }
                    vk::RenderGraph graph(rendererFrameGraphCapacity());
                    bool rejected = false;
                    try {
                        (void)compositeScene.registerPasses(graph, frame, badView,
                            cullPlan, nullptr, candidatePost, items, cullIndex, badExtent, {});
                    } catch (const std::exception& e) {
                        rejected = std::string(e.what()) == expectedError;
                    }
                    expect(rejected, "invalid composite view passed preflight");
                    bool noSceneResource = false;
                    try { (void)graph.getResourceId(view.names->nameHDRTarget); }
                    catch (const std::runtime_error&) { noSceneResource = true; }
                    expect(noSceneResource, "rejected view declared a graph target");
                    compositeScene.lightCullingPass()->validateDispatch({0, 0}, extent);
                    // No prepareFrame call between rejection and retry.
                    try { registerView(graph); }
                    catch (const std::exception& e) {
                        throw std::runtime_error(std::string(
                            "valid composite retry after preflight rejection failed: ") + e.what());
                    }
                    graph.compile();
                    compositeScene.prepareFrame(0, items, cullIndex);
                }
                // A pre-sealed light lane is rejected after HZB/culling
                // preflight. Retire only that independently owned light lane,
                // then retry without resetting the scene or HZB frame state.
                {
                    auto* light = compositeScene.lightCullingPass();
                    light->prepareDispatch({0, 0}, view.view, view.proj, extent);
                    vk::RenderGraph graph(rendererFrameGraphCapacity());
                    bool rejected = false;
                    try {
                        (void)compositeScene.registerPasses(graph, frame, view, cullPlan,
                            nullptr, &compositePost, items, cullIndex, extent, {});
                    } catch (const std::logic_error& e) {
                        rejected = std::string(e.what()) ==
                            "LightCullingPass: view dispatch is already prepared";
                    }
                    expect(rejected, "pre-sealed light lane passed scene preflight");
                    bool noClusterResource = false;
                    try { (void)graph.getResourceId(view.names->nameClusterGrid); }
                    catch (const std::runtime_error&) { noClusterResource = true; }
                    expect(noClusterResource, "rejected light lane declared cluster resources");
                    light->beginFrame(0);
                    try { registerView(graph); }
                    catch (const std::exception& e) {
                        throw std::runtime_error(std::string(
                            "valid retry after sealed light rejection failed: ") + e.what());
                    }
                    graph.compile();
                    compositeScene.prepareFrame(0, items, cullIndex);
                }
                for (const auto wrong : wrongSpans) {
                    bool rejected = false;
                    try { compositeScene.prepareFrame(0, wrong, cullIndex); }
                    catch (const std::invalid_argument& e) {
                        rejected = std::string(e.what()) ==
                            "ScenePass: draw index and frame items differ";
                    }
                    expect(rejected, "rejected frame damaged culling admission");
                }
                // Successful registration requires the original nonzero draw
                // count and valid bounds/indirect resources to have survived.
                vk::RenderGraph firstGraph(rendererFrameGraphCapacity());
                registerView(firstGraph);
                firstGraph.compile();
                const auto expectViewStillSealed = [&] {
                    vk::RenderGraph duplicate(rendererFrameGraphCapacity());
                    bool stillSealed = false;
                    try { registerView(duplicate); }
                    catch (const std::logic_error& e) {
                        stillSealed = std::string(e.what()) ==
                            "HZBPass: view dispatch is already prepared";
                    }
                    expect(stillSealed, "rejected frame cleared the prepared view seal");
                };
                for (const auto wrong : wrongSpans) {
                    bool rejected = false;
                    try { compositeScene.prepareFrame(0, wrong, cullIndex); }
                    catch (const std::invalid_argument&) { rejected = true; }
                    expect(rejected, "mismatched frame was accepted after view declaration");
                    expectViewStillSealed();
                }
                // Corrupt the later classified item in place to exercise
                // rejection after an otherwise valid first culling entry.
                // Restore the borrowed submission before touching the graph.
                for (bool corruptEligibility : {false, true}) {
                    const auto original = items[1];
                    if (corruptEligibility) items[1].cullingEligible = false;
                    else items[1].cullingIndex = 99;
                    bool rejected = false;
                    try { compositeScene.prepareFrame(0, items, cullIndex); }
                    catch (const std::logic_error& e) {
                        rejected = std::string(e.what()) ==
                            "ScenePass: culling classification no longer matches draw submission";
                    }
                    items[1] = original;
                    expect(rejected, "corrupt late culling item was not rejected");
                    expectViewStillSealed();
                }
                std::array<Drawable::Item, 3> oversized{};
                for (auto& item : oversized) item.bounds.radius = 1.0f;
                FrameDrawIndex oversizedIndex(3, 3);
                oversizedIndex.rebuild(oversized, 3);
                bool rejectedCapacity = false;
                try { compositeScene.prepareFrame(0, oversized, oversizedIndex); }
                catch (const std::logic_error& e) {
                    rejectedCapacity = std::string(e.what()) ==
                        "ScenePass: culling admission exceeds prepared capacity";
                }
                expect(rejectedCapacity, "oversized culling stream was accepted");
                expectViewStillSealed();
                bool rejectedSlot = false;
                try { compositeScene.prepareFrame(1, items, cullIndex); }
                catch (const std::out_of_range&) { rejectedSlot = true; }
                expect(rejectedSlot, "unallocated frame slot was accepted");
                expectViewStillSealed();
                // A successful new frame deliberately expires the previous seal.
                compositeScene.prepareFrame(0, items, cullIndex);
                vk::RenderGraph retryGraph(rendererFrameGraphCapacity());
                registerView(retryGraph);
                retryGraph.compile();
                std::cout << "composite culling slot and view seal preserved after rejection\n";
            }
            {
                // The classified stream is borrowed by scene and shadow
                // declarations. Test these consumers independently of the
                // already-covered direct-family admission below.
                std::array<Drawable::Item, 2> items{};
                FrameDrawIndex frameIndex(2, 0);
                frameIndex.rebuild(items, 0);
                const auto otherItems = items;
                const std::array<std::span<const Drawable::Item>, 2> mismatches{
                    std::span<const Drawable::Item>(items).first(1), otherItems};
                scene.prepareFrame(0, items, frameIndex);
                for (const auto wrong : mismatches) {
                    bool rejected = false;
                    try { scene.prepareFrame(0, wrong, frameIndex); }
                    catch (const std::invalid_argument& e) {
                        rejected = std::string(e.what()) ==
                            "ScenePass: draw index and frame items differ";
                    }
                    expect(rejected, "scene preparation accepted mismatched storage");
                    vk::RenderGraph noWrites(vk::RenderGraphCapacity{});
                    rejected = false;
                    try {
                        (void)scene.registerPasses(noWrites, frame, family[0], plan, nullptr,
                                                   nullptr, wrong, frameIndex, extent, {});
                    } catch (const std::invalid_argument& e) {
                        rejected = std::string(e.what()) ==
                            "ScenePass: draw index and frame items differ";
                    }
                    expect(rejected, "scene registration touched graph before rejecting storage");
                }
                scene.prepareFrame(0, items, frameIndex);
                FrameDrawIndex emptyIndex(0, 0);
                emptyIndex.rebuild({}, 0);
                scene.prepareFrame(0, {}, emptyIndex);

                ShadowPassConfig shadowConfig;
                shadowConfig.framesInFlight = 1;
                shadowConfig.shadowMapSize = 16;
                shadowConfig.shadowCascadeCount = 1;
                shadowConfig.shadowAtlasSize = 0;
                ShadowPass shadow(&ctx, shadowConfig);
                shadow.initialize(viewOwner.layout(), materialLayout.handle);
                for (const auto wrong : mismatches) {
                    vk::RenderGraph noWrites(vk::RenderGraphCapacity{});
                    bool rejected = false;
                    try {
                        shadow.registerPasses(noWrites, frame, VK_NULL_HANDLE, frameIndex,
                                              true, {&mesh, &materials, wrong});
                    } catch (const std::invalid_argument& e) {
                        rejected = std::string(e.what()) ==
                            "ShadowPass: draw index and frame items differ";
                    }
                    expect(rejected, "shadow registration touched graph before rejecting storage");
                }
                vk::RenderGraph shadowGraph(rendererFrameGraphCapacity());
                shadow.registerResources(shadowGraph, 0);
                shadow.registerPasses(shadowGraph, frame, VK_NULL_HANDLE, frameIndex,
                                      false, {&mesh, &materials, items});
                shadowGraph.compile();
                vk::RenderGraph rasterGraph(rendererFrameGraphCapacity());
                shadow.registerResources(rasterGraph, 0);
                shadow.registerPasses(rasterGraph, frame, VK_NULL_HANDLE, frameIndex,
                                      true, {&mesh, &materials, items});
                rasterGraph.compile();
                vk::RenderGraph emptyShadowGraph(rendererFrameGraphCapacity());
                shadow.registerResources(emptyShadowGraph, 0);
                shadow.registerPasses(emptyShadowGraph, frame, VK_NULL_HANDLE, emptyIndex,
                                      false, {&mesh, &materials, {}});
                emptyShadowGraph.compile();

                shadowConfig.shadowsEnabled = false;
                ShadowPass disabledShadow(&ctx, shadowConfig);
                disabledShadow.initialize(viewOwner.layout(), materialLayout.handle);
                vk::RenderGraph disabledGraph(vk::RenderGraphCapacity{});
                // No shadow targets means this public consumer returns before
                // it needs to inspect the otherwise irrelevant draw binding.
                disabledShadow.registerPasses(disabledGraph, frame, VK_NULL_HANDLE,
                                              frameIndex, false, {nullptr, nullptr, {}});
            }
            {
                // Frame classification and the borrowed MeshPass can come
                // from different owners; reject incompatible generations
                // before registering either eye in the graph.
                auto disabledConfig = meshConfig;
                disabledConfig.analyticUnlitGuides = false;
                MeshPass disabledMesh(&ctx, disabledConfig);
                expect(!disabledMesh.analyticUnlitGuidesAvailable(),
                       "disabled guide generation unexpectedly has guide pipelines");
                ScenePass disabledScene({.context = &ctx, .descriptors = &pool,
                    .framesInFlight = 1, .maxCullingDrawsPerFrame = 0,
                    .viewSetLayout = viewOwner.layout(), .colorFormat = format,
                    .depthFormat = VK_FORMAT_D32_SFLOAT, .samples = samples,
                    .directOutput = true, .lightsBuffers = lights,
                    .meshPass = &disabledMesh, .materials = &materials});
                disabledScene.prepare(extent.width, extent.height);

                for (bool doubleSided : {false, true}) {
                    std::array<Drawable::Item, 1> guideItems{};
                    guideItems[0].executionClass = MaterialExecutionClass::OpaqueUnlitGuide;
                    guideItems[0].doubleSided = doubleSided;
                    FrameDrawIndex guideIndex(1, 0);
                    guideIndex.rebuild(guideItems, 0);
                    const auto bucket = doubleSided
                        ? FrameDrawIndex::OpaqueBucket::GuideDoubleFull
                        : FrameDrawIndex::OpaqueBucket::GuideSingleFull;
                    expect(guideIndex.opaqueIndices(OpaqueDrawPhase::Early, bucket).size() == 1,
                           "fixture guide did not enter the intended bucket");

                    FrameRenderPlan opaquePlan{};
                    opaquePlan.hasOpaqueMeshDraws = true;
                    const auto otherItems = guideItems;
                    const auto expectItemMismatch = [&](std::span<const Drawable::Item> wrongItems) {
                        vk::RenderGraph noWrites(vk::RenderGraphCapacity{});
                        bool rejected = false;
                        try {
                            scene.registerDirectFamily(noWrites, frame, family, opaquePlan,
                                                       &text, wrongItems, guideIndex);
                        } catch (const std::invalid_argument& error) {
                            rejected = std::string(error.what()) ==
                                "ScenePass: draw index and frame items differ";
                        }
                        expect(rejected, "mismatched frame items reached graph declaration");
                    };
                    expectItemMismatch({});
                    expectItemMismatch(otherItems); // same length, different storage
                    auto expectGuideRejection = [&](ScenePass& owner,
                                                    const FrameRenderPlan& candidate) {
                        // A zero-capacity graph makes any attempted declaration
                        // fail separately from the expected admission error.
                        vk::RenderGraph noWrites(vk::RenderGraphCapacity{});
                        bool rejected = false;
                        try {
                            owner.registerDirectFamily(noWrites, frame, family, candidate,
                                                       &text, guideItems, guideIndex);
                        } catch (const std::invalid_argument& error) {
                            rejected = std::string(error.what()) ==
                                "ScenePass: guide draws require an admitted direct guide pipeline";
                        }
                        expect(rejected, "guide mismatch did not reject before graph declaration");
                    };
                    expectGuideRejection(scene, plan);
                    expectGuideRejection(disabledScene, opaquePlan);

                    vk::RenderGraph admitted(rendererFrameGraphCapacity());
                    scene.registerDirectFamily(admitted, frame, family, opaquePlan,
                                               &text, guideItems, guideIndex);
                }

                std::array<Drawable::Item, 1> ordinaryItems{};
                FrameDrawIndex ordinaryIndex(1, 0, false);
                ordinaryIndex.rebuild(ordinaryItems, 0);
                FrameRenderPlan ordinaryPlan{};
                ordinaryPlan.hasOpaqueMeshDraws = true;
                vk::RenderGraph ordinaryGraph(rendererFrameGraphCapacity());
                disabledScene.registerDirectFamily(ordinaryGraph, frame, family, ordinaryPlan,
                                                   &text, ordinaryItems, ordinaryIndex);
                vk::RenderGraph emptyGraph(rendererFrameGraphCapacity());
                disabledScene.registerDirectFamily(emptyGraph, frame, family, plan,
                                                   &text, {}, index);
            }
            // A zero-capacity graph proves rejection happens before even the
            // first resource is registered, including errors in the second eye.
            for (unsigned failure = 0; failure < 10; ++failure) {
                auto bad = family;
                if (failure == 0) bad[1].targetImageView = VK_NULL_HANDLE;
                if (failure == 1) bad[1].resourceViewSlot = 0;
                if (failure == 2) bad[1].sceneTargets.depth = bad[0].sceneTargets.depth;
                if (failure == 3) bad[1].sceneTargets.postReadsDepth = true;
                if (failure == 4) bad[1].sceneTargets.samples = static_cast<VkSampleCountFlagBits>(3);
                if (failure == 5) bad[1].sceneTargets.colorResolve.view = VK_NULL_HANDLE;
                if (failure == 5 && count == 1) bad[1].sceneTargets.colorResolve = bad[0].sceneTargets.color;
                if (failure == 6) bad[1].offset.x = 1;
                if (failure == 7) bad[1].sceneTargets.key.frameSlot = 1;
                if (failure == 8) {
                    bad[1].densityMap = {bad[1].targetImage, bad[1].targetImageView};
                    bad[1].sceneTargets.densityMap = bad[1].densityMap;
                }
                if (failure == 9) {
                    bad[1].densityMap.image = bad[1].targetImage;
                }
                vk::RenderGraph noWrites(vk::RenderGraphCapacity{});
                rejected = false;
                try { scene.registerDirectFamily(noWrites, frame, bad, plan, &text, {}, index); }
                catch (const std::invalid_argument&) { rejected = true; }
                expect(rejected, "bad family reached graph declaration");
            }
            // A local XZ quad is projected onto screen XY. The guide shader
            // consumes its vertex colors as metric ring parameters.
            std::array<vk::Vertex, 4> guideVertices{};
            guideVertices[0].position = {-0.8f, 0.0f, -0.8f};
            guideVertices[1].position = { 0.8f, 0.0f, -0.8f};
            guideVertices[2].position = { 0.8f, 0.0f,  0.8f};
            guideVertices[3].position = {-0.8f, 0.0f,  0.8f};
            guideVertices[0].uv = {0, 0}; guideVertices[1].uv = {1, 0};
            guideVertices[2].uv = {1, 1}; guideVertices[3].uv = {0, 1};
            for (auto& vertex : guideVertices) vertex.color = {0.55f, 0.55f, 0.16f, 1.0f};
            constexpr std::array<std::uint32_t, 6> guideIndices{0, 1, 2, 0, 2, 3};
            // Exercise the same adopted-static replay and product pulse used
            // by Room01s3, instead of hand-constructing a classified draw.
            scene::SceneHandle guideScene;
            guideScene.meshes.push_back(std::make_unique<vk::Mesh>(
                ctx, guideVertices.data(), guideVertices.size(),
                guideIndices.data(), guideIndices.size()));
            guideScene.materials.push_back(guideHandle);
            guideScene.staticInstanceBuffer = std::make_shared<vk::Buffer>(
                ctx, sizeof(vk::InstanceData), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                vk::BufferLocation::HostVisible);
            guideScene.staticInstanceBuffer->write(&vk::kIdentityInstance, sizeof(vk::kIdentityInstance));
            scene::SceneHandle::StaticBatch batch{};
            batch.instanceCount = 1;
            batch.bounds = guideScene.meshes[0]->bounds();
            batch.castShadows = false;
            guideScene.staticOpaqueBatches.push_back(batch);
            DrawQueue guideQueue(ctx, 1, 4, &materials, &mesh, 4);
            scene::StaticSceneDrawCache guideCache(guideScene);
            std::vector<Drawable::Item> guideItems;
            guideItems.reserve(guideQueue.drawItemCapacity());
            FrameDrawIndex guideIndex(1, 0, true, true);
            const auto coldPulse = mdojo::computeDojoFloorPulse(
                1.5f, true, true, false, false, true, false);
            guideQueue.drawStaticScene(guideCache, math::mat4(1),
                                       coldPulse.deckTint, coldPulse.deckEmissiveScale);
            expect(guideCache.cachedItemCount() == 1 && guideQueue.items().size() == 1 &&
                       guideQueue.items()[0].baseColorTint == coldPulse.deckTint,
                   "cold guide cache did not publish the animated tint");
            FrameRenderPlan guidePlan{};
            guidePlan.hasOpaqueMeshDraws = true;
            math::mat4 guideProjection(0.0f);
            guideProjection[0][0] = 1.0f; // x -> clip x
            guideProjection[2][1] = 1.0f; // z -> clip y
            guideProjection[3][2] = 0.5f; // floor depth
            guideProjection[3][3] = 1.0f;
            std::array<std::uint8_t, pixelBytes * 2> skyPixels{};
            std::array<std::uint8_t, pixelBytes * 2> guidePixels{};
            // Cases 3/4 shift only one eye beyond the guide's bounding sphere,
            // proving culling and recorded-view evidence are per-eye. Case 5
            // checks the animated guide's trough; case 7 checks its peak.
            std::array<std::uint8_t, pixelBytes * 2> texturedControl{};
            for (unsigned scenario = 0; scenario < 10; ++scenario) {
                const bool hud = scenario == 1;
                const bool guide = scenario >= 2;
                if (guide) {
                    const auto pulse = mdojo::computeDojoFloorPulse(
                        scenario == 7 ? 1.5f : -1.5f,
                        scenario == 5 || scenario == 7, true, false, false, true, false);
                    guideQueue.resetPerFrame(0);
                    guideQueue.drawStaticScene(guideCache, math::mat4(1),
                                               pulse.deckTint, pulse.deckEmissiveScale);
                    guideQueue.takeItems(guideItems);
                    expect(guideItems.size() == 1 &&
                               guideItems[0].executionClass == MaterialExecutionClass::OpaqueUnlitGuide &&
                               guideItems[0].baseColorTint == pulse.deckTint &&
                               DrawQueue::analyticGuideDrawSupported(guideItems[0]),
                           "cached product floor pulse did not preserve guide classification and tint");
                    if (scenario >= 8) {
                        auto& item = guideItems[0];
                        item.material = texturedHandle;
                        item.executionClass = scenario == 8 ? MaterialExecutionClass::CorePbr
                            : MaterialExecutionClass::OpaqueUnlitTextured;
                        item.baseColorTint = {0.8f, 0.7f, 0.9f, 1.0f};
                        auto deformed = item;
                        deformed.hasSkinning = true;
                        expect(DrawQueue::opaqueExecutionClass(deformed) == MaterialExecutionClass::CorePbr,
                               "textured specialization accepted skinning");
                    }
                    guideIndex.rebuild(guideItems, 0);
                }
                text.resetPerFrame(0);
                if (hud) {
                    for (std::uint32_t eye = 0; eye < 2; ++eye) {
                        text.emitTextGlyphs(0, "H", {10, 28}, 24, {1, 1, 1, 1}, extent,
                                            text_overlay::Scope::ViewLocal, eye);
                    }
                }
                for (unsigned eye = 0; eye < 2; ++eye) {
                    pbr::ViewBlock vb{};
                    vb.viewProjection = guide ? guideProjection : math::mat4(1);
                    if ((scenario == 3 && eye == 1) || (scenario == 4 && eye == 0))
                        vb.viewProjection[3][0] = 3.0f;
                    vb.invViewProjection = math::mat4(1);
                    vb.sunDirParam = {0, 1, 0, 0};
                    vb.presentParams = {hud ? 0.f : (eye == 0 ? 1.f : .5f), 0, 0, 0};
                    views[eye]->write(&vb, sizeof(vb));
                    family[eye].viewProj = vb.viewProjection;
                }
                vk::Buffer readback(ctx, pixelBytes * 2, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                    vk::BufferLocation::HostVisible);
                vk::RenderGraph graph(rendererFrameGraphCapacity());
                std::uint32_t recordedViewMask = 0;
                scene.registerDirectFamily(graph, frame, family, guide ? guidePlan : plan, &text,
                    guide ? std::span<const Drawable::Item>(guideItems) : std::span<const Drawable::Item>{},
                    guide ? guideIndex : index, &recordedViewMask);
                auto copy = graph.addPass("Readback");
                for (const auto& v : family) copy.read(v.names->nameTarget, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
                copy.execute([&family, &readback](VkCommandBuffer cmd) {
                    for (unsigned eye = 0; eye < 2; ++eye) {
                        VkBufferImageCopy region{};
                        region.bufferOffset = eye * pixelBytes;
                        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                        region.imageExtent = {extent.width, extent.height, 1};
                        vkCmdCopyImageToBuffer(cmd, family[eye].targetImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            readback.handle(), 1, &region);
                    }
                }).build();
                graph.compile();
                Commands commands(dev);
                VkCommandBufferBeginInfo begin{};
                begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                VK_CHECK(vkBeginCommandBuffer(commands.buffer, &begin));
                graph.execute(commands.buffer);
                VkMemoryBarrier barrier{};
                barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                vkCmdPipelineBarrier(commands.buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                    0, 1, &barrier, 0, nullptr, 0, nullptr);
                commands.submitAndWait();
                if (scenario >= 8) {
                    const auto* bytes = static_cast<const std::uint8_t*>(readback.mapped());
                    expect(recordedViewMask == 0, "textured surface claimed guide recording");
                    if (scenario == 8) std::copy_n(bytes, texturedControl.size(), texturedControl.begin());
                    else {
                        unsigned differentFromSky = 0;
                        for (std::size_t i = 0; i < texturedControl.size(); ++i) {
                            expect(std::abs(int(bytes[i]) - int(texturedControl[i])) <= 1,
                                   "textured unlit pixels disagree with general shader");
                            differentFromSky += bytes[i] != skyPixels[i];
                        }
                        expect(differentFromSky > pixelBytes / 4, "textured parity test drew no surface");
                    }
                    continue;
                }
                const std::uint32_t expectedMask = (scenario == 2 || scenario >= 5) ? 3u :
                    scenario == 3 ? 1u : scenario == 4 ? 2u : 0u;
                expect(recordedViewMask == expectedMask,
                       "guide command recording did not match the two-eye scenario");
                const auto* pixels = static_cast<const std::uint8_t*>(readback.mapped());
                if (scenario == 0) std::copy_n(pixels, skyPixels.size(), skyPixels.begin());
                if (scenario == 2) std::copy_n(pixels, guidePixels.size(), guidePixels.begin());
                for (unsigned eye = 0; eye < 2; ++eye) {
                    unsigned bright = 0, dark = 0, redGuide = 0, changed = 0, dimmed = 0, lightened = 0;
                    unsigned hexDetail = 0;
                    for (unsigned offset = eye * pixelBytes; offset < (eye + 1) * pixelBytes; offset += 4) {
                        if (hud) {
                            bright += pixels[offset] > 200;
                            dark += pixels[offset] == 0;
                            expect(pixels[offset] == pixels[offset + 1] && pixels[offset] == pixels[offset + 2],
                                   "HUD or resolve introduced colored output");
                        } else if (guide && (expectedMask & (1u << eye))) {
                            const auto pixel = (offset - eye * pixelBytes) / 4;
                            const auto x = pixel % extent.width;
                            const auto y = pixel / extent.width;
                            // Outside the rectangle (half extent .55), but
                            // inside the deck: tile seams must supply surface
                            // detail independently of the broad guide ring.
                            const float localX = 2.f * (x + .5f) / extent.width - 1.f;
                            const float localZ = 2.f * (y + .5f) / extent.height - 1.f;
                            if (std::abs(localX) > .62f && std::abs(localX) < .78f &&
                                std::abs(localZ) < .20f) {
                                const auto center = eye * pixelBytes +
                                    ((extent.height / 2) * extent.width + extent.width / 2) * 4;
                                hexDetail += pixels[offset] > pixels[center] + 6;
                            }
                            // Exclude the reddish sky outside the projected
                            // floor so it cannot masquerade as a guide ring.
                            if (x >= 3 * extent.width / 16 && x < 13 * extent.width / 16 &&
                                y >= extent.height / 5 && y < 4 * extent.height / 5) {
                                redGuide += pixels[offset] > pixels[offset + 1] + 30 && pixels[offset] > 80;
                                if (scenario == 5)
                                    dimmed += guidePixels[offset] > pixels[offset] + 2;
                                if (scenario == 7)
                                    lightened += pixels[offset] > guidePixels[offset] + 2;
                            }
                            changed += std::abs(static_cast<int>(pixels[offset]) -
                                                static_cast<int>(skyPixels[offset])) > 10;
                            expect(pixels[offset + 3] == 255, "guide output lost opaque alpha");
                        } else {
                            const float exposure = eye == 0 ? 1.f : .5f;
                            for (unsigned channel = 0; channel < 3; ++channel) {
                                const auto expected = encode(exposure * (.25f / static_cast<float>(1u << channel)));
                                expect(std::abs(static_cast<int>(pixels[offset + channel]) - static_cast<int>(expected)) <= 1,
                                       "sky exposure/sRGB/resolve pixels disagree");
                            }
                            expect(pixels[offset + 3] == 255, "sky did not cover clear pixels");
                        }
                    }
                    if (hud) expect(bright > 4 && dark > extent.width * extent.height / 2,
                                    "HUD was absent, exposed, or erased by sky/resolve");
                    if (guide && (expectedMask & (1u << eye))) {
                        const auto center = eye * pixelBytes + ((extent.height / 2) * extent.width + extent.width / 2) * 4;
                        const auto corner = eye * pixelBytes;
                        expect(redGuide > 20 && changed > 100,
                               "guide ring or floor was absent from the eye output");
                        expect(hexDetail > 2, "hex surface detail is absent outside the broad floor guides");
                        if (scenario == 5)
                            expect(dimmed > 20, "breathing did not dim guide pixels in this eye");
                        if (scenario == 7)
                            expect(lightened > 20, "breathing did not brighten guide pixels in this eye");
                        if (scenario == 5 || scenario == 7) {
                            for (unsigned channel = 0; channel < 4; ++channel)
                                expect(pixels[center + channel] == guidePixels[center + channel],
                                       "guide breathing changed the matte floor center");
                        }
                        if (scenario == 6) {
                            unsigned different = 0;
                            for (unsigned offset = eye * pixelBytes; offset < (eye + 1) * pixelBytes; ++offset)
                                different += std::abs(static_cast<int>(pixels[offset]) -
                                                      static_cast<int>(guidePixels[offset])) > 1;
                            expect(different == 0, "animated tint contaminated the cached static floor");
                        }
                        expect(pixels[center] < 80 && pixels[center + 1] < 80,
                               "guide ring interior is not the expected dark matte");
                        expect(std::abs(static_cast<int>(pixels[corner]) - static_cast<int>(skyPixels[corner])) <= 1,
                               "guide modified sky outside the quad");
                    }
                }
            }
            // Exercise the product HUD adapter with its real font and TextPass.
            // This larger independent target keeps authored-size glyphs visible;
            // the 64x40 guide fixture above deliberately tests other geometry.
            constexpr VkExtent2D hudExtent{512, 536};
            constexpr std::size_t hudEyeBytes = hudExtent.width * hudExtent.height * 4;
            DirectForwardTargets hudTargets(ctx, 1);
            hudTargets.prepareTargetsIfNeeded({.extent = hudExtent, .colorFormat = format,
                .depthFormat = VK_FORMAT_D32_SFLOAT, .samples = samples});
            hudTargets.commitPreparedTargets();
            std::array<std::unique_ptr<vk::Image>, 2> hudOutputs;
            auto hudFamily = family;
            for (unsigned eye = 0; eye < 2; ++eye) {
                vk::Image::CreateInfo imageInfo;
                imageInfo.width = hudExtent.width; imageInfo.height = hudExtent.height;
                imageInfo.format = format;
                imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                imageInfo.createSampler = false;
                hudOutputs[eye] = std::make_unique<vk::Image>(ctx, imageInfo);
                auto& v = hudFamily[eye];
                v.extent = hudExtent;
                v.targetImage = hudOutputs[eye]->handle();
                v.targetImageView = hudOutputs[eye]->view();
                v.sceneTargets = hudTargets.sceneTargets({0, eye}, v);
            }
            FrameViews xrViews{};
            xrViews.layout = PresentationLayout::XR;
            xrViews.count = 2;
            struct HudTextSink {
                TextPass& pass;
                VkExtent2D extent;
                bool includeShadow;
                const FrameViews& xrViews;
                unsigned calls = 0;
                const FrameViews& frameViews() const noexcept { return xrViews; }
                void drawText(std::string_view, math::vec2, float, const math::vec4&) {
                    expect(false, "XR Quest HUD must submit per-eye ViewLocal glyphs via drawTextForView");
                }
                bool drawTextForView(std::uint32_t viewSlot, std::string_view value,
                                     math::vec2 anchor, float size,
                                     const math::vec4& color) {
                    expect(viewSlot < 2, "unexpected XR HUD viewSlot");
                    const unsigned callIndex = calls++;
                    const bool isShadow = ((callIndex / 2u) % 2u) == 0u;
                    if (!isShadow || includeShadow) {
                        pass.emitTextGlyphs(0, value, anchor, size, color, extent,
                                            text_overlay::Scope::ViewLocal, viewSlot);
                    }
                    return true;
                }
            };
            const auto measure = [&](std::string_view value) {
                auto bounds = text.font()->horizontalBounds(value);
                bounds.left /= text.font()->pixelHeight();
                bounds.right /= text.font()->pixelHeight();
                return std::optional{bounds};
            };
            auto renderHud = [&](const mdojo::QuestHudComposition& hud, unsigned mode,
                                 double elapsed = 0.0) {
                text.resetPerFrame(0);
                HudTextSink sink{text, hudExtent, mode == 2, xrViews};
                if (mode != 0) {
                    mdojo::drawQuestHud(sink, hud, hudExtent.width, hudExtent.height, measure, elapsed);
                    expect(sink.calls == 4 * hud.lineCount,
                           "HUD adapter did not submit shadow and foreground for both XR eyes");
                }
                vk::Buffer readback(ctx, hudEyeBytes * 2, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                    vk::BufferLocation::HostVisible);
                vk::RenderGraph graph(rendererFrameGraphCapacity());
                scene.registerDirectFamily(graph, frame, hudFamily, plan, &text, {}, index);
                auto copy = graph.addPass("HudReadback");
                for (const auto& v : hudFamily)
                    copy.read(v.names->nameTarget, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                              VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                              VK_IMAGE_ASPECT_COLOR_BIT);
                copy.execute([&hudFamily, &readback, hudExtent](VkCommandBuffer cmd) {
                    for (unsigned eye = 0; eye < 2; ++eye) {
                        VkBufferImageCopy region{};
                        region.bufferOffset = eye * hudEyeBytes;
                        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                        region.imageExtent = {hudExtent.width, hudExtent.height, 1};
                        vkCmdCopyImageToBuffer(cmd, hudFamily[eye].targetImage,
                            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.handle(), 1, &region);
                    }
                }).build();
                graph.compile();
                Commands commands(dev);
                VkCommandBufferBeginInfo begin{};
                begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                VK_CHECK(vkBeginCommandBuffer(commands.buffer, &begin));
                graph.execute(commands.buffer);
                VkMemoryBarrier barrier{};
                barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                vkCmdPipelineBarrier(commands.buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
                commands.submitAndWait();
                const auto* bytes = static_cast<const std::uint8_t*>(readback.mapped());
                return std::vector<std::uint8_t>(bytes, bytes + hudEyeBytes * 2);
            };
            for (bool longLine : {false, true}) {
                mdojo::QuestHudComposition hud;
                const std::string label = longLine ? std::string(100, 'W') : "HUD STATUS";
                hud.append(42, 30, mdojo::QuestHudTone::Primary, "%s", label.c_str());
                const auto bounds = measure(label);
                expect(bounds && bounds->hasInk && bounds->left < 0.0f,
                       "HUD fixture must exercise a negative glyph bearing");
                const auto fit = mdojo::questHudPlacement(hud.lines[0], hudExtent.width, hudExtent.height, bounds);
                const float scale = std::min(hudExtent.width / 1680.0f, hudExtent.height / 1760.0f);
                expect(longLine ? fit.size < 30 * scale : fit.size == 30 * scale,
                       "HUD fixture did not exercise the expected fit branch");
                const auto background = renderHud(hud, 0);
                const auto foreground = renderHud(hud, 1);
                const auto combined = renderHud(hud, 2);
                for (unsigned eye = 0; eye < 2; ++eye) {
                    unsigned foregroundPixels = 0, shadowPixels = 0;
                    for (unsigned y = 0; y < hudExtent.height; ++y) {
                        for (unsigned x = 0; x < hudExtent.width; ++x) {
                            const auto offset = eye * hudEyeBytes + (y * hudExtent.width + x) * 4;
                            bool fgChanged = false, shadowChanged = false;
                            for (unsigned channel = 0; channel < 3; ++channel) {
                                fgChanged |= std::abs(int(foreground[offset + channel]) -
                                                      int(background[offset + channel])) > 1;
                                shadowChanged |= std::abs(int(combined[offset + channel]) -
                                                          int(foreground[offset + channel])) > 1;
                            }
                            foregroundPixels += fgChanged;
                            shadowPixels += shadowChanged;
                            // Allow one raster pixel for sampling/rounding at the margin.
                            if (x + 1 < 34 * scale || x > hudExtent.width - 34 * scale)
                                expect(!fgChanged && !shadowChanged, "HUD pixels crossed the fitted margin");
                        }
                    }
                    expect(foregroundPixels > 0 && shadowPixels > 0,
                           "fitted HUD foreground or contrast shadow missing from eye output");
                }
            }
            // The shared Basic HUD can publish three lines at once. Exercise
            // its documented maximum glyph demand through the same adapter,
            // rather than multiplying a single-line result in the test.
            mdojo::QuestHudComposition fullHud;
            const std::string maxLabel(127, 'W');
            for (float y : {42.0f, 80.0f, 118.0f})
                fullHud.append(y, 30.0f, mdojo::QuestHudTone::Primary, "%s", maxLabel.c_str());
            const auto emptyHudPixels = renderHud(fullHud, 0);
            const auto foregroundHudPixels = renderHud(fullHud, 1);
            const auto completeHudPixels = renderHud(fullHud, 2);
            const float hudScale = std::min(hudExtent.width / 1680.0f, hudExtent.height / 1760.0f);
            for (unsigned eye = 0; eye < 2; ++eye) {
                for (std::size_t line = 0; line < fullHud.lineCount; ++line) {
                    const auto startY = static_cast<unsigned>(fullHud.lines[line].y * hudScale);
                    const auto endY = line + 1 < fullHud.lineCount
                        ? static_cast<unsigned>(fullHud.lines[line + 1].y * hudScale)
                        : hudExtent.height;
                    unsigned foregroundPixels = 0, shadowPixels = 0;
                    for (unsigned y = startY; y < endY; ++y) {
                        for (unsigned x = 0; x < hudExtent.width; ++x) {
                            const auto offset = eye * hudEyeBytes + (y * hudExtent.width + x) * 4;
                            bool foreground = false, shadow = false;
                            for (unsigned channel = 0; channel < 3; ++channel) {
                                foreground |= std::abs(int(foregroundHudPixels[offset + channel]) -
                                                       int(emptyHudPixels[offset + channel])) > 1;
                                shadow |= std::abs(int(completeHudPixels[offset + channel]) -
                                                   int(foregroundHudPixels[offset + channel])) > 1;
                            }
                            foregroundPixels += foreground;
                            shadowPixels += shadow;
                            if (x + 1 < 34 * hudScale || x > hudExtent.width - 34 * hudScale)
                                expect(!foreground && !shadow, "three-line HUD crossed the fitted margin");
                        }
                    }
                    expect(foregroundPixels > 0 && shadowPixels > 0,
                           "three-line HUD lost a line or its shadow in an eye output");
                }
            }
            mdojo::QuestHudComposition threatHud;
            threatHud.append(42, 30, mdojo::QuestHudTone::Threat, "%s", "INCOMING");
            const auto threatBase = renderHud(threatHud, 2, 0.0);
            const auto threatPeak = renderHud(threatHud, 2, 0.8);
            for (unsigned eye = 0; eye < 2; ++eye) {
                unsigned brighter = 0;
                for (std::size_t offset = eye * hudEyeBytes; offset < (eye + 1) * hudEyeBytes; offset += 4) {
                    brighter += threatPeak[offset + 1] > threatBase[offset + 1] + 1;
                    expect(threatPeak[offset + 3] == threatBase[offset + 3],
                           "combat highlight changed HUD output coverage");
                }
                expect(brighter > 0, "combat highlight did not change visible HUD pixels in this eye");
            }
            expect(mesh.drawCommandCounts().known && mesh.drawCommandCounts().directCalls > 0,
                   "actual GPU fixture commands must produce diagnostic mesh draw counts");
            ++checked;
            std::cout << "samples=" << count
                      << ": guide admission, per-eye culling/pixels and stereo sky/HUD/resolve passed\n";
        }
        expect(checked > 0, "no supported sample count exercised");
        std::cout << "direct_scene_gpu_contract: OK\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n'; return 1;
    }
}
