#include "PostProcessPipeline.h"
#include "PostProcessPass.h"
#include "FrameGraphCapacity.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/CameraSnapshot.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Image.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#if defined(MDOJO_WRAP_DESCRIPTOR_ALLOC)
namespace {
bool failNextDescriptorAllocation = false;
}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL __real_vkAllocateDescriptorSets(
    VkDevice device, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* sets);
extern "C" VKAPI_ATTR VkResult VKAPI_CALL __wrap_vkAllocateDescriptorSets(
    VkDevice device, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* sets) {
    if (failNextDescriptorAllocation) {
        failNextDescriptorAllocation = false;
        return VK_ERROR_OUT_OF_POOL_MEMORY;
    }
    return __real_vkAllocateDescriptorSets(device, info, sets);
}
#endif

namespace {
using namespace mgfx;

template <typename Handle>
Handle fakeHandle(std::uintptr_t value) {
    if constexpr (std::is_pointer_v<Handle>) return reinterpret_cast<Handle>(value);
    else return static_cast<Handle>(value);
}

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void checkPostProcessLifecycle(vk::Context& ctx, vk::Image& black) {
    vk::DescriptorAllocator pool(ctx, 16, {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 32},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 48}});
    PostProcessPipeline::Config config{};
    config.framesInFlight = 1;
    config.quality = RenderQuality::basic();
    config.presentationColorFormat = VK_FORMAT_R8G8B8A8_SRGB;
    config.presentationDepthFormat = VK_FORMAT_D32_SFLOAT;
    config.blackStubHDR = &black;
    config.postProcess.autoExposureEnabled = false;

    vk::Buffer left(ctx, sizeof(pbr::ViewBlock), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                    vk::BufferLocation::HostVisible);
    vk::Buffer right(ctx, sizeof(pbr::ViewBlock), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                     vk::BufferLocation::HostVisible);
    vk::Buffer atmosphere(ctx, sizeof(pbr::AtmosphereBlock), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                          vk::BufferLocation::HostVisible);
    vk::Buffer tooSmall(ctx, 1, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                        vk::BufferLocation::HostVisible);
    vk::Buffer wrongUsage(ctx, sizeof(pbr::ViewBlock), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                          vk::BufferLocation::HostVisible);
    const std::vector<vk::Buffer*> views{&left, &right};
    const std::vector<vk::Buffer*> atmospheres{&atmosphere};
    PostProcessPipeline pipeline(&ctx, &pool, config);
    const auto expectInvalid = [&](VkExtent2D extent, const std::vector<vk::Buffer*>& v,
                                   const std::vector<vk::Buffer*>& a) {
        bool rejected = false;
        try { pipeline.initialize(extent, v, a); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "incomplete post-process initialization was accepted");
        require(pipeline.hdrPass()->extent().width == 0 &&
                    pipeline.hdrPass()->extent().height == 0,
                "invalid inputs created HDR targets");
    };
    expectInvalid({0, 16}, views, atmospheres);
    expectInvalid({16, 0}, views, atmospheres);
    expectInvalid({16, 16}, {&left}, atmospheres);
    expectInvalid({16, 16}, views, {});
    expectInvalid({16, 16}, {&left, nullptr}, atmospheres);
    expectInvalid({16, 16}, {&left, &tooSmall}, atmospheres);
    expectInvalid({16, 16}, {&left, &wrongUsage}, atmospheres);
    expectInvalid({16, 16}, views, {nullptr});
    expectInvalid({16, 16}, views, {&tooSmall});

    const auto checkTargets = [](const PostProcessPipeline& owner) {
        for (std::uint32_t slot = 0; slot < 2; ++slot) {
            const auto targets = owner.sceneTargets({0, slot});
            require(targets.color.valid() && targets.depth.valid() &&
                        targets.extent.width == 16 && targets.extent.height == 16,
                    "initialized post-process owner lacks an eye target");
        }
    };
    pipeline.initialize({16, 16}, views, atmospheres);
    checkTargets(pipeline);

    // A rejected later eye must not clear the previously published family.
    // The same contract also protects the direct family preparation entry.
    std::array<FrameViewNames, 2> compositionNames{};
    std::array<FrameViewContext, 2> compositionViews{};
    for (std::uint32_t slot = 0; slot < compositionViews.size(); ++slot) {
        compositionViews[slot].names = &compositionNames[slot];
        compositionViews[slot].resourceViewSlot = slot;
        compositionViews[slot].viewCount = 2;
        compositionViews[slot].targetImageView = pipeline.sceneTargets({0, slot}).color.view;
        compositionViews[slot].extent = {16, 16};
    }
    vk::FrameContext compositionFrame{};
    auto* post = pipeline.postProcessPass();
    require(post != nullptr, "initialized owner lacks post-process pass");
    FrameViewContext monoComposition = compositionViews[0];
    monoComposition.viewCount = 1;
    pipeline.prepareCompositionFamily(compositionFrame,
        std::span<const FrameViewContext>(&monoComposition, 1));
    post->validatePreparedView({0, 0}, monoComposition);
    pipeline.prepareCompositionFamily(compositionFrame, compositionViews);
    const auto checkPrepared = [&] {
        for (std::uint32_t slot = 0; slot < compositionViews.size(); ++slot)
            post->validatePreparedView({0, slot}, compositionViews[slot]);
    };
    checkPrepared();
    auto invalidViews = compositionViews;
    invalidViews[0].extent = {12, 12}; // Detect partial replacement of eye zero.
    invalidViews[1].targetImageView = VK_NULL_HANDLE;
    bool invalidRejected = false;
    try { pipeline.prepareCompositionFamily(compositionFrame, invalidViews); }
    catch (const std::invalid_argument&) { invalidRejected = true; }
    require(invalidRejected, "invalid second composition eye was accepted");
    checkPrepared();

    // The pass exposes descriptor sets for its existing descriptor ownership
    // interface; temporarily hide the second slot without destroying it.
    auto& descriptors = post->descriptorSets();
    require(descriptors.size() >= 2 && descriptors[1] != VK_NULL_HANDLE,
            "second composition descriptor is unavailable in the fixture");
    const VkDescriptorSet savedDescriptor = descriptors[1];
    descriptors[1] = VK_NULL_HANDLE;
    bool missingRejected = false;
    try { pipeline.prepareCompositionFamily(compositionFrame, compositionViews); }
    catch (const std::logic_error&) { missingRejected = true; }
    descriptors[1] = savedDescriptor;
    require(missingRejected, "missing second composition descriptor was accepted");
    checkPrepared();
    compositionViews[0].extent = {12, 12};
    pipeline.prepareCompositionFamily(compositionFrame, compositionViews);
    checkPrepared();

    // A live descriptor set can still name the wrong image. Use another real
    // sampled view so the descriptor write itself is valid on the test device.
    auto* hdr = pipeline.hdrPass();
    const auto& secondHdr = hdr->hdrTarget(0, 1);
    const VkSampler sampler = hdr->hdrSampler();
    require(secondHdr.image != VK_NULL_HANDLE && secondHdr.view != VK_NULL_HANDLE &&
                sampler != VK_NULL_HANDLE && black.view() != secondHdr.view,
            "composition identity fixture lacks distinct sampled views");
    require(post->hasHdrDescriptor({0, 1}, secondHdr.view, sampler),
            "initial second-eye HDR descriptor is not current");
    post->updateHdrDescriptor(0, 1, VK_NULL_HANDLE, sampler);
    post->updateHdrDescriptor(0, 1, secondHdr.view, VK_NULL_HANDLE);
    post->updateHdrDescriptor(1, 1, black.view(), sampler);
    post->updateHdrDescriptor(0, 2, black.view(), sampler);
    require(post->hasHdrDescriptor({0, 1}, secondHdr.view, sampler),
            "invalid publication changed the valid HDR descriptor");

    post->updateHdrDescriptor(0, 1, black.view(), sampler);
    require(post->hasHdrDescriptor({0, 1}, black.view(), sampler) &&
                !post->hasHdrDescriptor({0, 1}, secondHdr.view, sampler),
            "second-eye stale descriptor was not published");
    auto changedViews = compositionViews;
    changedViews[0].extent = {13, 13};
    bool staleFamilyRejected = false;
    try { pipeline.prepareCompositionFamily(compositionFrame, changedViews); }
    catch (const std::logic_error& e) {
        staleFamilyRejected = std::string(e.what()) ==
            "PostProcessPipeline: composition HDR descriptor is not current";
    }
    require(staleFamilyRejected, "stale second-eye descriptor was accepted");
    checkPrepared();

    // One available pass slot makes a successful retry prove that the failed
    // registration did not consume the graph's presentation pass slot.
    compositionNames[1].nameHDRTarget = "Composition_HDR";
    compositionNames[1].nameTarget = "Composition_Target";
    compositionNames[1].namePostProcess = "Composition_Post";
    auto capacity = rendererFrameGraphCapacity();
    capacity.passes = 1;
    vk::RenderGraph graph(capacity);
    graph.registerImage(compositionNames[1].nameHDRTarget, secondHdr.image);
    graph.registerImage(compositionNames[1].nameTarget, secondHdr.image);
    graph.registerBuffer("Shared_AutoExposureValue", left.handle());
    bool staleRegistrationRejected = false;
    try { pipeline.registerComposition(graph, compositionFrame, compositionViews[1], false, nullptr); }
    catch (const std::logic_error& e) {
        staleRegistrationRejected = std::string(e.what()) ==
            "PostProcessPipeline: composition HDR descriptor is not current";
    }
    require(staleRegistrationRejected, "stale descriptor was accepted by direct registration");
    post->updateHdrDescriptor(0, 1, secondHdr.view, sampler);
    pipeline.registerComposition(graph, compositionFrame, compositionViews[1], false, nullptr);
    pipeline.prepareCompositionFamily(compositionFrame, changedViews);
    for (std::uint32_t slot = 0; slot < changedViews.size(); ++slot)
        post->validatePreparedView({0, slot}, changedViews[slot]);
    compositionViews = changedViews;

    // A failed format candidate must never turn a later no-throw commit into
    // publication of an empty pipeline over the accepted live generation.
    const auto cwdBeforeFormatFailure = std::filesystem::current_path();
    const auto missingFormatShaderDir = cwdBeforeFormatFailure / "shaders";
    require(std::filesystem::is_directory(missingFormatShaderDir) &&
                !std::filesystem::exists(missingFormatShaderDir / "shaders/post.vert.spv"),
            "format failure fixture does not isolate the shader path");
    bool formatFailure = false;
    {
        struct RestoreDirectory {
            std::filesystem::path path;
            ~RestoreDirectory() {
                std::error_code ignored;
                std::filesystem::current_path(path, ignored);
            }
        } restore{cwdBeforeFormatFailure};
        std::filesystem::current_path(missingFormatShaderDir);
        try { pipeline.preparePresentationColorFormat(VK_FORMAT_R8G8B8A8_UNORM); }
        catch (const std::runtime_error& e) {
            formatFailure = std::string(e.what()) ==
                "failed to open shader file: shaders/post.vert.spv";
        }
    }
    require(formatFailure, "format candidate did not fail at shader loading");
    pipeline.commitPreparedPresentationColorFormat();
    pipeline.validateCompositionFamily(compositionFrame, compositionViews);
    checkPrepared();
    pipeline.preparePresentationColorFormat(VK_FORMAT_R8G8B8A8_UNORM);
    pipeline.commitPreparedPresentationColorFormat();
    pipeline.validateCompositionFamily(compositionFrame, compositionViews);
    checkPrepared();

    bool duplicateRejected = false;
    try { pipeline.initialize({16, 16}, views, atmospheres); }
    catch (const std::logic_error&) { duplicateRejected = true; }
    require(duplicateRejected, "post-process owner accepted duplicate initialization");
    checkTargets(pipeline);
    pipeline.destroyTargets();

    const auto expectUnavailable = [](auto&& operation, const char* message) {
        bool rejected = false;
        try { operation(); }
        catch (const std::logic_error&) { rejected = true; }
        require(rejected, message);
    };
    expectUnavailable([&] { (void)pipeline.sceneTargets({0, 0}); },
                      "scene targets available after teardown");
    expectUnavailable([&] { (void)pipeline.prepareTargetsIfNeeded({20, 20}, VK_FORMAT_D32_SFLOAT); },
                      "target refresh accepted after teardown");
    expectUnavailable([&] { pipeline.refreshRuntimeState(); },
                      "runtime refresh accepted after teardown");
    expectUnavailable([&] { pipeline.initialize({16, 16}, views, atmospheres); },
                      "torn-down owner accepted reinitialization");
    PostProcessPipeline fresh(&ctx, &pool, config);
    fresh.initialize({16, 16}, views, atmospheres);
    checkTargets(fresh);

    // Shader paths are relative to the process working directory. Starting in
    // its existing shaders directory makes the post shader unavailable after
    // HDR allocation, without changing files or adding a production test hook.
    PostProcessPipeline failed(&ctx, &pool, config);
    const auto originalDirectory = std::filesystem::current_path();
    const auto missingShaderDirectory = originalDirectory / "shaders";
    require(std::filesystem::is_directory(missingShaderDirectory) &&
                !std::filesystem::exists(missingShaderDirectory / "shaders/post.vert.spv"),
            "missing-shader fixture is not isolated from the normal shader path");
    bool shaderRejected = false;
    {
        struct RestoreWorkingDirectory {
            std::filesystem::path path;
            ~RestoreWorkingDirectory() {
                std::error_code ignored;
                std::filesystem::current_path(path, ignored);
            }
        } restore{originalDirectory};
        std::filesystem::current_path(missingShaderDirectory);
        try { failed.initialize({16, 16}, views, atmospheres); }
        catch (const std::runtime_error& e) {
            shaderRejected = std::string(e.what()) ==
                "failed to open shader file: shaders/post.vert.spv";
        }
    }
    require(std::filesystem::current_path() == originalDirectory,
            "working directory was not restored after shader failure");
    require(shaderRejected, "post-process initialization did not fail at shader loading");
    require(failed.hdrPass()->extent().width == 16 && failed.hdrPass()->extent().height == 16,
            "failure occurred before HDR targets were created");
    expectUnavailable([&] { (void)failed.sceneTargets({0, 0}); },
                      "partially initialized owner exposed scene targets");
    expectUnavailable([&] { (void)failed.prepareTargetsIfNeeded({20, 20}, VK_FORMAT_D32_SFLOAT); },
                      "partially initialized owner accepted target refresh");
    expectUnavailable([&] { failed.refreshRuntimeState(); },
                      "partially initialized owner accepted runtime refresh");
    expectUnavailable([&] { failed.initialize({16, 16}, views, atmospheres); },
                      "partially initialized owner accepted reinitialization");
    bool exposureUnavailable = false;
    try { failed.validateExposureFamily({}, {}); }
    catch (const std::logic_error& e) {
        exposureUnavailable = std::string(e.what()) ==
            "PostProcessPipeline: exposure generation is not available";
    }
    require(exposureUnavailable, "partially initialized owner admitted exposure");
    failed.destroyTargets();
    PostProcessPipeline recovered(&ctx, &pool, config);
    recovered.initialize({16, 16}, views, atmospheres);
    checkTargets(recovered);
}

template <typename Exception>
void rejectsBeforeGraph(PostProcessPipeline& pipeline, const vk::FrameContext& frame,
                        std::span<const FrameViewContext> views, const char* expected) {
    // A graph with no vocabulary cannot accept any resource declaration.
    // A capacity error instead of the expected exception exposes late admission.
    vk::RenderGraph graph(vk::RenderGraphCapacity{});
    bool rejected = false;
    try {
        pipeline.registerExposurePasses(graph, frame, views);
    } catch (const Exception& e) {
        rejected = std::string(e.what()) == expected;
    }
    require(rejected, "invalid family did not reject before exposure registration");
}

void registerValidFamily(PostProcessPipeline& pipeline, const vk::FrameContext& frame,
                         std::span<const FrameViewContext> views) {
    vk::RenderGraph graph(rendererFrameGraphCapacity());
    for (const auto& view : views) {
        const auto& target = pipeline.hdrPass()->hdrTarget(frame.frameIndex, view.resourceViewSlot);
        graph.registerImage(view.names->nameHDRTarget, target.image, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    pipeline.registerExposurePasses(graph, frame, views);
    (void)graph.getResourceId("Shared_AutoExposureValue");
    (void)graph.getResourceId("Shared_AutoExposureHistogram");
    graph.compile();
}

void checkInitializedExposureBindings(vk::Context& ctx, vk::Image& black) {
    vk::DescriptorAllocator pool(ctx, 16, {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 32},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 48}});
    PostProcessPipeline::Config config{};
    config.framesInFlight = 1;
    config.quality = RenderQuality::basic();
    config.presentationColorFormat = VK_FORMAT_R8G8B8A8_SRGB;
    config.presentationDepthFormat = VK_FORMAT_D32_SFLOAT;
    config.blackStubHDR = &black;
    config.postProcess.autoExposureEnabled = true;

    vk::Buffer left(ctx, sizeof(pbr::ViewBlock), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                    vk::BufferLocation::HostVisible);
    vk::Buffer right(ctx, sizeof(pbr::ViewBlock), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                     vk::BufferLocation::HostVisible);
    vk::Buffer atmosphere(ctx, sizeof(pbr::AtmosphereBlock), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                          vk::BufferLocation::HostVisible);
    const std::vector<vk::Buffer*> viewBuffers{&left, &right};
    const std::vector<vk::Buffer*> atmospheres{&atmosphere};
    PostProcessPipeline pipeline(&ctx, &pool, config);
    pipeline.initialize({16, 16}, viewBuffers, atmospheres);

    std::array<FrameViewNames, 2> names{};
    names[0].nameHDRTarget = "Initialized_Left_HDR";
    names[0].nameAutoExposure = "Initialized_Left_Exposure";
    names[1].nameHDRTarget = "Initialized_Right_HDR";
    names[1].nameAutoExposure = "Initialized_Right_Exposure";
    std::array<FrameViewContext, 2> stereo{};
    for (std::uint32_t i = 0; i < stereo.size(); ++i) {
        stereo[i].names = &names[i];
        stereo[i].resourceViewSlot = i;
        stereo[i].viewCount = 2;
    }
    vk::FrameContext frame{};
    frame.deltaSeconds = 1.0 / 72.0;
    FrameViewContext mono = stereo[0];
    mono.viewCount = 1;
    const std::span<const FrameViewContext> monoFamily(&mono, 1);
    auto* exposure = pipeline.autoExposurePass();
    auto* hdr = pipeline.hdrPass();
    const auto& second = hdr->hdrTarget(0, 1);
    const VkSampler sampler = hdr->hdrSampler();
    require(exposure && exposure->prepared() && second.view != VK_NULL_HANDLE &&
                sampler != VK_NULL_HANDLE && black.view() != second.view,
            "initialized exposure fixture lacks distinct sampled views");
    require(exposure->hasHdrDescriptor(0, 1, second.view, sampler),
            "initialized exposure binding was not published");
    pipeline.validateExposureFamily(frame, monoFamily);
    pipeline.validateExposureFamily(frame, stereo);
    registerValidFamily(pipeline, frame, monoFamily);
    registerValidFamily(pipeline, frame, stereo);

    exposure->updateDescriptors(0, 1, VK_NULL_HANDLE, sampler);
    exposure->updateDescriptors(0, 1, second.view, VK_NULL_HANDLE);
    exposure->updateDescriptors(1, 1, black.view(), sampler);
    exposure->updateDescriptors(0, 2, black.view(), sampler);
    require(exposure->hasHdrDescriptor(0, 1, second.view, sampler),
            "invalid exposure update changed a current binding");
    // Use an actual sampled image view: no invalid handle reaches Vulkan.
    exposure->updateDescriptors(0, 1, black.view(), sampler);
    require(exposure->hasHdrDescriptor(0, 1, black.view(), sampler) &&
                !exposure->hasHdrDescriptor(0, 1, second.view, sampler),
            "stale exposure binding was not published");
    bool rejected = false;
    try { pipeline.validateExposureFamily(frame, stereo); }
    catch (const std::logic_error& e) {
        rejected = std::string(e.what()) ==
            "PostProcessPipeline: exposure HDR descriptor is not current";
    }
    require(rejected, "stale second-eye exposure binding passed family admission");

    vk::RenderGraph graph(rendererFrameGraphCapacity());
    for (const auto& view : stereo)
        graph.registerImage(view.names->nameHDRTarget,
                            hdr->hdrTarget(0, view.resourceViewSlot).image);
    rejected = false;
    try { pipeline.registerExposurePasses(graph, frame, stereo); }
    catch (const std::logic_error& e) {
        rejected = std::string(e.what()) ==
            "PostProcessPipeline: exposure HDR descriptor is not current";
    }
    require(rejected, "stale second-eye exposure binding passed registration");
    for (const char* name : {"Shared_AutoExposureValue", "Shared_AutoExposureHistogram"}) {
        bool missing = false;
        try { (void)graph.getResourceId(name); }
        catch (const std::runtime_error&) { missing = true; }
        require(missing, "stale exposure binding declared a graph buffer");
    }

    // Disabled adaptation retains exposure but does not sample either HDR view.
    pipeline.setAutoExposureEnabled(false);
    vk::RenderGraph disabledGraph(rendererFrameGraphCapacity());
    pipeline.registerExposurePasses(disabledGraph, frame, stereo);
    (void)disabledGraph.getResourceId("Shared_AutoExposureValue");
    bool noHistogram = false;
    try { (void)disabledGraph.getResourceId("Shared_AutoExposureHistogram"); }
    catch (const std::runtime_error&) { noHistogram = true; }
    require(noHistogram, "disabled adaptation declared a histogram");
    pipeline.setAutoExposureEnabled(true);
    pipeline.refreshRuntimeState();
    require(exposure->hasHdrDescriptor(0, 1, second.view, sampler),
            "runtime refresh did not republish the accepted HDR binding");
    pipeline.validateExposureFamily(frame, stereo);
    pipeline.registerExposurePasses(graph, frame, stereo);
    (void)graph.getResourceId("Shared_AutoExposureValue");
    (void)graph.getResourceId("Shared_AutoExposureHistogram");
    graph.compile();

    // A candidate target generation must not affect the live descriptors
    // until the containing pipeline commits every dependent owner.
    auto* post = pipeline.postProcessPass();
    require(post != nullptr, "initialized owner lacks a composition pass");
    std::array<VkImageView, 2> originalViews{};
    for (std::uint32_t slot = 0; slot < stereo.size(); ++slot) {
        originalViews[slot] = hdr->hdrTarget(0, slot).view;
        stereo[slot].targetImageView = black.view();
        stereo[slot].extent = {16, 16};
    }
    pipeline.prepareCompositionFamily(frame, stereo);
    const auto checkBindings = [&](const std::array<VkImageView, 2>& expected) {
        for (std::uint32_t slot = 0; slot < stereo.size(); ++slot) {
            require(hdr->hdrTarget(0, slot).view == expected[slot],
                    "HDR target changed outside generation commit");
            require(exposure->hasHdrDescriptor(0, slot, expected[slot], sampler),
                    "exposure descriptor disagrees with the live HDR target");
            require(post->hasHdrDescriptor({0, slot}, expected[slot], sampler),
                    "composition descriptor disagrees with the live HDR target");
        }
        pipeline.validateExposureFamily(frame, stereo);
        pipeline.validateCompositionFamily(frame, stereo);
    };
    checkBindings(originalViews);
    require(pipeline.prepareTargetsIfNeeded({20, 18}, VK_FORMAT_D32_SFLOAT),
            "HDR resize candidate was not prepared");
    checkBindings(originalViews);
    pipeline.discardPreparedTargets();
    checkBindings(originalViews);

    // Descriptor-set preflight failure must discard the private candidate,
    // leaving the accepted targets and bindings usable for a later retry.
    auto& postSets = post->descriptorSets();
    require(postSets.size() >= 2 && postSets[1] != VK_NULL_HANDLE,
            "target refresh fixture lacks the second post descriptor set");
    const VkDescriptorSet savedSet = postSets[1];
    postSets[1] = VK_NULL_HANDLE;
    bool failedPreparation = false;
    try { (void)pipeline.prepareTargetsIfNeeded({20, 18}, VK_FORMAT_D32_SFLOAT); }
    catch (const std::runtime_error& e) {
        failedPreparation = std::string(e.what()) ==
            "PostProcessPipeline target publication contains a null post descriptor set";
    }
    postSets[1] = savedSet;
    require(failedPreparation, "invalid second-eye descriptor admitted target refresh");
    pipeline.commitPreparedTargets(); // The failed candidate cannot be committed later.
    checkBindings(originalViews);

    require(pipeline.prepareTargetsIfNeeded({20, 18}, VK_FORMAT_D32_SFLOAT),
            "HDR resize did not prepare after failed candidate");
    checkBindings(originalViews);
    pipeline.commitPreparedTargets();
    std::array<VkImageView, 2> replacementViews{};
    for (std::uint32_t slot = 0; slot < stereo.size(); ++slot) {
        replacementViews[slot] = hdr->hdrTarget(0, slot).view;
        require(replacementViews[slot] != VK_NULL_HANDLE &&
                    replacementViews[slot] != originalViews[slot],
                "committed HDR target did not replace its prior view");
    }
    require(hdr->extent().width == 20 && hdr->extent().height == 18,
            "committed HDR extent is not the requested candidate");
    checkBindings(replacementViews);
    pipeline.prepareCompositionFamily(frame, stereo);
    registerValidFamily(pipeline, frame, stereo);

    config.postProcess.autoExposureEnabled = false;
    PostProcessPipeline neutral(&ctx, &pool, config);
    neutral.initialize({16, 16}, viewBuffers, atmospheres);
    require(neutral.autoExposurePass() == nullptr, "neutral owner unexpectedly owns adaptation");
    vk::RenderGraph neutralGraph(rendererFrameGraphCapacity());
    neutral.registerExposurePasses(neutralGraph, frame, stereo);
    (void)neutralGraph.getResourceId("Shared_AutoExposureValue");
    noHistogram = false;
    try { (void)neutralGraph.getResourceId("Shared_AutoExposureHistogram"); }
    catch (const std::runtime_error&) { noHistogram = true; }
    require(noHistogram, "neutral exposure declared a histogram");
}

void checkHdrConfigAdmission(vk::Context& ctx) {
    HDRPassConfig config{};
    config.framesInFlight = 1;
    const auto expectInvalid = [](auto&& operation, const char* message) {
        bool rejected = false;
        try { operation(); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, message);
    };
    expectInvalid([&] { HDRPass invalid(nullptr, config); },
                  "HDR owner accepted a null context");

    std::array<HDRPassConfig, 3> invalidConfigs{config, config, config};
    invalidConfigs[0].framesInFlight = 0;
    invalidConfigs[1].hdrFormat = VK_FORMAT_UNDEFINED;
    invalidConfigs[2].depthFormat = VK_FORMAT_UNDEFINED;
    for (const auto& invalid : invalidConfigs) {
        expectInvalid([&] { HDRPass owner(&ctx, invalid); },
                      "HDR owner accepted an invalid constructor config");
    }

    HDRPass owner(&ctx, config);
    owner.initialize({16, 16});
    const auto captureTargets = [&] {
        std::array<std::array<FrameImageTarget, 2>, 2> targets{};
        for (std::uint32_t slot = 0; slot < 2; ++slot) {
            const auto& color = owner.hdrTarget(0, slot);
            const auto& depth = owner.depthTarget(0, slot);
            targets[slot] = {{{color.image, color.view}, {depth.image, depth.view}}};
            require(targets[slot][0].valid() && targets[slot][1].valid(),
                    "HDR generation is missing a required eye target");
        }
        return targets;
    };
    const auto sameTargets = [](const auto& a, const auto& b) {
        for (std::size_t slot = 0; slot < a.size(); ++slot)
            for (std::size_t attachment = 0; attachment < a[slot].size(); ++attachment)
                if (a[slot][attachment].image != b[slot][attachment].image ||
                    a[slot][attachment].view != b[slot][attachment].view) return false;
        return true;
    };
    const auto replacedTargets = [](const auto& a, const auto& b) {
        for (std::size_t slot = 0; slot < a.size(); ++slot)
            for (std::size_t attachment = 0; attachment < a[slot].size(); ++attachment)
                if (a[slot][attachment].image == b[slot][attachment].image ||
                    a[slot][attachment].view == b[slot][attachment].view) return false;
        return true;
    };
    const auto sameConfig = [](const HDRPassConfig& a, const HDRPassConfig& b) {
        return a.hdrFormat == b.hdrFormat && a.depthFormat == b.depthFormat &&
               a.framesInFlight == b.framesInFlight &&
               a.refractionEnabled == b.refractionEnabled &&
               a.normalGBufferRequired == b.normalGBufferRequired;
    };
    const auto checkLive = [&](const auto& targets, const HDRPassConfig& expected,
                               VkExtent2D extent) {
        require(sameTargets(captureTargets(), targets) && sameConfig(owner.config(), expected) &&
                owner.extent().width == extent.width && owner.extent().height == extent.height,
                "HDR committed generation changed unexpectedly");
    };

    // Each malformed refresh must retain the candidate that was already prepared.
    for (const auto& invalid : invalidConfigs) {
        const auto original = captureTargets();
        const auto originalConfig = owner.config();
        const auto originalExtent = owner.extent();
        const VkExtent2D candidateExtent{originalExtent.width + 1, originalExtent.height + 1};
        require(owner.prepareTargetsIfNeeded(candidateExtent, config), "HDR candidate was not prepared");
        expectInvalid([&] { (void)owner.prepareTargetsIfNeeded(candidateExtent, invalid); },
                      "HDR refresh accepted an invalid config");
        checkLive(original, originalConfig, originalExtent);
        owner.commitPreparedTargets();
        const auto committed = captureTargets();
        require(replacedTargets(committed, original) && sameConfig(owner.config(), config) &&
                owner.extent().width == candidateExtent.width &&
                owner.extent().height == candidateExtent.height,
                "invalid HDR refresh discarded or replaced the prepared candidate");
    }

    for (const VkExtent2D suspended : {VkExtent2D{0, 17}, VkExtent2D{17, 0}}) {
        const auto original = captureTargets();
        const auto originalConfig = owner.config();
        const auto originalExtent = owner.extent();
        const VkExtent2D candidateExtent{originalExtent.width + 1, originalExtent.height + 1};
        require(owner.prepareTargetsIfNeeded(candidateExtent, config), "HDR candidate was not prepared");
        require(!owner.prepareTargetsIfNeeded(suspended, config), "zero extent prepared HDR targets");
        owner.commitPreparedTargets();
        checkLive(original, originalConfig, originalExtent);
    }
    const auto original = captureTargets();
    const auto oldExtent = owner.extent();
    const VkExtent2D finalExtent{oldExtent.width + 1, oldExtent.height + 1};
    require(owner.prepareTargetsIfNeeded(finalExtent, config), "HDR retry did not prepare targets");
    owner.commitPreparedTargets();
    const auto committed = captureTargets();
    require(replacedTargets(committed, original) && sameConfig(owner.config(), config) &&
            owner.extent().width == finalExtent.width && owner.extent().height == finalExtent.height,
            "valid HDR retry did not commit");
}

void checkCompositeHdrFormats(vk::Context& ctx, vk::DescriptorAllocator& pool,
                              vk::Image& black) {
    PostProcessPipeline::Config config{};
    config.framesInFlight = 1;
    config.quality = RenderQuality::basic();
    config.presentationColorFormat = VK_FORMAT_R8G8B8A8_SRGB;
    config.presentationDepthFormat = VK_FORMAT_D32_SFLOAT;
    config.blackStubHDR = &black;
    config.postProcess.autoExposureEnabled = false;

    auto invalid = config;
    invalid.postProcess.hdrFormat = VK_FORMAT_UNDEFINED;
    bool rejected = false;
    try { PostProcessPipeline owner(&ctx, &pool, invalid); }
    catch (const std::invalid_argument& e) {
        rejected = std::string(e.what()) ==
            "PostProcessPipeline requires a complete generation config";
    }
    require(rejected, "composite owner accepted an undefined HDR format");

    const auto verify = [&](VkFormat format) {
        config.postProcess.hdrFormat = format;
        PostProcessPipeline pipeline(&ctx, &pool, config);
        HDRPass* hdr = pipeline.hdrPass();
        require(hdr->config().hdrFormat == format,
                "initial HDR owner does not inherit the requested format");
        hdr->initialize({16, 16});
        const auto verifyEyes = [&](VkExtent2D extent) {
            require(hdr->config().hdrFormat == format &&
                    hdr->extent().width == extent.width && hdr->extent().height == extent.height,
                    "committed HDR generation has the wrong format or extent");
            for (std::uint32_t slot = 0; slot < 2; ++slot) {
                FrameViewNames names{};
                names.nameHDRTarget = "Format_HDR";
                names.nameDepth = "Format_Depth";
                FrameViewContext view{};
                view.names = &names;
                view.resourceViewSlot = slot;
                view.sceneTargets.key = {0, slot};
                view.sceneTargets.extent = hdr->extent();
                view.sceneTargets.colorFormat = format;
                view.sceneTargets.depthFormat = hdr->config().depthFormat;
                view.sceneTargets.postReadsDepth = pipeline.requiresSceneDepth();
                const auto& color = hdr->hdrTarget(0, slot);
                const auto& depth = hdr->depthTarget(0, slot);
                view.sceneTargets.color = {color.image, color.view};
                view.sceneTargets.depth = {depth.image, depth.view};
                require(view.sceneTargets.color.valid() && view.sceneTargets.depth.valid(),
                        "HDR format fixture has missing eye attachments");
                vk::FrameContext frame{};
                vk::RenderGraph graph(rendererFrameGraphCapacity());
                pipeline.registerEyeTargets(graph, frame, view, FrameRenderPlan{});
                (void)graph.getResourceId(names.nameHDRTarget);
                (void)graph.getResourceId(names.nameDepth);
            }
        };
        verifyEyes({16, 16});
        require(hdr->prepareTargetsIfNeeded({20, 18}, hdr->config()),
                "HDR format resize did not prepare a candidate");
        verifyEyes({16, 16});
        hdr->commitPreparedTargets();
        verifyEyes({20, 18});
    };

    const VkFormat defaultFormat = config.postProcess.hdrFormat;
    verify(defaultFormat);
    VkFormat alternate = VK_FORMAT_UNDEFINED;
    for (const VkFormat candidate : {VK_FORMAT_R8G8B8A8_UNORM,
                                     VK_FORMAT_B10G11R11_UFLOAT_PACK32,
                                     VK_FORMAT_R32G32B32A32_SFLOAT}) {
        VkImageFormatProperties properties{};
        const VkResult supported = vkGetPhysicalDeviceImageFormatProperties(
            ctx.device().physical(), candidate, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, 0, &properties);
        if (candidate != defaultFormat && supported == VK_SUCCESS &&
            properties.maxExtent.width >= 20 && properties.maxExtent.height >= 18 &&
            (properties.sampleCounts & VK_SAMPLE_COUNT_1_BIT)) {
            alternate = candidate;
            break;
        }
    }
    if (alternate == VK_FORMAT_UNDEFINED) {
        std::cout << "SKIP: no supported non-default HDR image format\n";
    } else {
        std::cout << "HDR alternate format: " << static_cast<int>(alternate) << '\n';
        verify(alternate);
    }
}

void checkTaaAdmission(vk::Context& ctx, vk::DescriptorAllocator& pool, vk::Image& black) {
    PostProcessPipeline::Config config{};
    config.framesInFlight = 1;
    config.quality = RenderQuality::basic();
    config.presentationColorFormat = VK_FORMAT_R8G8B8A8_SRGB;
    config.presentationDepthFormat = VK_FORMAT_D32_SFLOAT;
    config.blackStubHDR = &black;
    config.postProcess.autoExposureEnabled = false;
    for (const bool fxaa : {false, true}) {
        config.quality.antialiasingFXAA = fxaa;
        config.quality.antialiasingTAA = true;
        bool rejected = false;
        try { PostProcessPipeline pipeline(&ctx, &pool, config); }
        catch (const std::invalid_argument& e) {
            rejected = std::string(e.what()) ==
                "PostProcessPipeline: TAA is unavailable until temporal history is submission-safe; use FXAA";
        }
        require(rejected, "explicit TAA request was not rejected by post-process owner");

        config.quality.antialiasingTAA = false;
        PostProcessPipeline pipeline(&ctx, &pool, config);
        require(!pipeline.taaEnabled() && pipeline.taaPass() == nullptr && pipeline.hdrPass(),
                "TAA-off post-process owner was not admitted without a TAA pass");
    }
}

void checkCommittedEyeTargets(PostProcessPipeline& pipeline, const vk::FrameContext& frame) {
    using TargetField = FrameImageTarget FrameSceneTargets::*;
    using NameField = std::string FrameViewNames::*;
    const std::array<TargetField, 5> targetFields{&FrameSceneTargets::color,
        &FrameSceneTargets::depth, &FrameSceneTargets::opaqueCopy,
        &FrameSceneTargets::normal, &FrameSceneTargets::velocity};
    const std::array<NameField, 5> nameFields{&FrameViewNames::nameHDRTarget,
        &FrameViewNames::nameDepth, &FrameViewNames::nameOpaqueCopy,
        &FrameViewNames::nameNormal, &FrameViewNames::nameVelocity};
    FrameViewNames names{};
    names.nameHDRTarget = "Identity_HDR";
    names.nameDepth = "Identity_Depth";
    names.nameOpaqueCopy = "Identity_Copy";
    names.nameNormal = "Identity_Normal";
    names.nameVelocity = "Identity_Velocity";
    auto* hdr = pipeline.hdrPass();
    const auto borrow = [](const HDRPass::Target& t) { return FrameImageTarget{t.image, t.view}; };
    const auto snapshot = [&](std::uint32_t slot) {
        FrameSceneTargets t{};
        t.key = {frame.frameIndex, slot};
        t.extent = hdr->extent();
        t.colorFormat = hdr->config().hdrFormat;
        t.depthFormat = hdr->config().depthFormat;
        t.postReadsDepth = pipeline.requiresSceneDepth();
        t.color = borrow(hdr->hdrTarget(frame.frameIndex, slot));
        t.depth = borrow(hdr->depthTarget(frame.frameIndex, slot));
        t.opaqueCopy = borrow(hdr->opaqueSceneTarget(frame.frameIndex, slot));
        t.normal = borrow(hdr->normalTarget(frame.frameIndex, slot));
        t.velocity = borrow(hdr->velocityTarget(frame.frameIndex, slot));
        return t;
    };

    for (std::uint32_t slot = 0; slot < 2; ++slot) {
        const auto good = snapshot(slot);
        const auto other = snapshot(1 - slot);
        for (unsigned mask = 0; mask < 4; ++mask) {
            FrameRenderPlan plan{};
            plan.refractionEnabled = (mask & 1) != 0;
            plan.writeNormalGBuffer = (mask & 2) != 0;
            const std::array<bool, 5> enabled{true, true, plan.refractionEnabled,
                plan.writeNormalGBuffer, plan.writeNormalGBuffer};
            FrameViewContext view{};
            view.names = &names;
            view.resourceViewSlot = slot;
            const auto rejectAndRetry = [&](const FrameSceneTargets& bad, const char* expected) {
                vk::RenderGraph graph(rendererFrameGraphCapacity());
                view.sceneTargets = bad;
                bool rejected = false;
                try { pipeline.registerEyeTargets(graph, frame, view, plan); }
                catch (const std::logic_error& e) { rejected = std::string(e.what()) == expected; }
                require(rejected, "invalid committed target snapshot was not rejected by its owner");
                for (std::size_t i = 0; i < nameFields.size(); ++i) {
                    if (!enabled[i]) continue;
                    bool missing = false;
                    try { (void)graph.getResourceId(names.*nameFields[i]); }
                    catch (const std::runtime_error&) { missing = true; }
                    require(missing, "invalid snapshot registered an eye target");
                }
                view.sceneTargets = good;
                pipeline.registerEyeTargets(graph, frame, view, plan);
                for (std::size_t i = 0; i < nameFields.size(); ++i)
                    if (enabled[i]) (void)graph.getResourceId(names.*nameFields[i]);
            };
            constexpr const char* identity =
                "PostProcessPipeline: scene target snapshot is not the committed HDR generation";
            constexpr const char* metadata =
                "PostProcessPipeline: scene target metadata is not the committed HDR generation";
            constexpr const char* snapshotError =
                "PostProcessPipeline: scene target snapshot does not match the frame plan";
            // Shared Composite admission rejects malformed identity or partial
            // handles before declaring any graph resource, then accepts a retry.
            auto malformed = good;
            malformed.key.frameSlot = frame.frameIndex + 1;
            rejectAndRetry(malformed, snapshotError);
            malformed = good;
            malformed.key.viewSlot = 1 - slot;
            rejectAndRetry(malformed, snapshotError);
            malformed = good;
            malformed.samples = VK_SAMPLE_COUNT_4_BIT;
            rejectAndRetry(malformed, snapshotError);
            malformed = good;
            malformed.colorResolve.image = good.color.image;
            rejectAndRetry(malformed, snapshotError);
            malformed = good;
            malformed.colorResolve.view = good.color.view;
            rejectAndRetry(malformed, snapshotError);
            for (std::size_t i = 0; i < targetFields.size(); ++i) {
                if (!enabled[i]) continue;
                malformed = good;
                (malformed.*targetFields[i]).image = VK_NULL_HANDLE;
                rejectAndRetry(malformed, snapshotError);
                malformed = good;
                (malformed.*targetFields[i]).view = VK_NULL_HANDLE;
                rejectAndRetry(malformed, snapshotError);
            }
            for (std::size_t i = 0; i < targetFields.size(); ++i) {
                if (!enabled[i]) continue;
                require((good.*targetFields[i]).valid() && (other.*targetFields[i]).valid(),
                        "missing stereo fixture target");
                require((good.*targetFields[i]).image != (other.*targetFields[i]).image &&
                        (good.*targetFields[i]).view != (other.*targetFields[i]).view,
                        "stereo fixture targets are not distinct");
                auto bad = good;
                (bad.*targetFields[i]).image = (other.*targetFields[i]).image;
                rejectAndRetry(bad, identity);
                bad = good;
                (bad.*targetFields[i]).view = (other.*targetFields[i]).view;
                rejectAndRetry(bad, identity);
            }
            auto bad = good;
            bad.extent.width += 1;
            rejectAndRetry(bad, metadata);
            bad = good;
            bad.extent.height = 0;
            rejectAndRetry(bad, metadata);
            bad = good;
            bad.colorFormat = VK_FORMAT_UNDEFINED;
            rejectAndRetry(bad, metadata);
            bad = good;
            bad.colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
            require(bad.colorFormat != good.colorFormat, "color format fixture did not differ");
            rejectAndRetry(bad, metadata);
            bad = good;
            bad.depthFormat = VK_FORMAT_UNDEFINED;
            rejectAndRetry(bad, metadata);
            bad = good;
            bad.depthFormat = VK_FORMAT_D16_UNORM;
            require(bad.depthFormat != good.depthFormat, "depth format fixture did not differ");
            rejectAndRetry(bad, metadata);
            bad = good;
            bad.postReadsDepth = !good.postReadsDepth;
            rejectAndRetry(bad, metadata);

            // Disabled optional branches must not inspect their borrowed targets.
            auto unused = good;
            for (std::size_t i = 2; i < targetFields.size(); ++i)
                if (!enabled[i]) unused.*targetFields[i] = {};
            vk::RenderGraph graph(rendererFrameGraphCapacity());
            view.sceneTargets = unused;
            pipeline.registerEyeTargets(graph, frame, view, plan);
            for (std::size_t i = 2; i < targetFields.size(); ++i)
                if (!enabled[i]) unused.*targetFields[i] = other.*targetFields[i];
            vk::RenderGraph otherGraph(rendererFrameGraphCapacity());
            view.sceneTargets = unused;
            pipeline.registerEyeTargets(otherGraph, frame, view, plan);
        }
    }
}

void checkHdrGenerationReplacement(PostProcessPipeline& pipeline, const vk::FrameContext& frame) {
    auto* hdr = pipeline.hdrPass();
    FrameViewNames names{};
    names.nameHDRTarget = "Generation_HDR";
    names.nameDepth = "Generation_Depth";
    FrameRenderPlan plan{}; // Only the required attachments participate.
    const auto snapshot = [&](std::uint32_t slot) {
        FrameSceneTargets targets{};
        targets.key = {frame.frameIndex, slot};
        targets.extent = hdr->extent();
        targets.colorFormat = hdr->config().hdrFormat;
        targets.depthFormat = hdr->config().depthFormat;
        targets.postReadsDepth = pipeline.requiresSceneDepth();
        const auto& color = hdr->hdrTarget(frame.frameIndex, slot);
        const auto& depth = hdr->depthTarget(frame.frameIndex, slot);
        targets.color = {color.image, color.view};
        targets.depth = {depth.image, depth.view};
        return targets;
    };
    const std::array<FrameSceneTargets, 2> original{snapshot(0), snapshot(1)};
    const auto admit = [&](std::uint32_t slot, const FrameSceneTargets& targets) {
        vk::RenderGraph graph(rendererFrameGraphCapacity());
        FrameViewContext view{};
        view.names = &names;
        view.resourceViewSlot = slot;
        view.sceneTargets = targets;
        pipeline.registerEyeTargets(graph, frame, view, plan);
        (void)graph.getResourceId(names.nameHDRTarget);
        (void)graph.getResourceId(names.nameDepth);
    };

    // A private same-extent candidate changes only an optional attachment
    // policy, so metadata cannot mask a failure to compare physical identity.
    auto replacementConfig = hdr->config();
    replacementConfig.refractionEnabled = !replacementConfig.refractionEnabled;
    const auto extent = hdr->extent();
    require(hdr->prepareTargetsIfNeeded(extent, replacementConfig), "no candidate HDR generation");
    for (std::uint32_t slot = 0; slot < 2; ++slot) admit(slot, original[slot]);
    hdr->discardPreparedTargets();
    for (std::uint32_t slot = 0; slot < 2; ++slot) admit(slot, original[slot]);

    require(hdr->prepareTargetsIfNeeded(extent, replacementConfig), "no replacement HDR generation");
    hdr->commitPreparedTargets();
    for (std::uint32_t slot = 0; slot < 2; ++slot) {
        const auto current = snapshot(slot);
        require(current.color.image != original[slot].color.image &&
                current.depth.image != original[slot].depth.image,
                "replacement did not change required image identities");
        vk::RenderGraph graph(rendererFrameGraphCapacity());
        FrameViewContext view{};
        view.names = &names;
        view.resourceViewSlot = slot;
        view.sceneTargets = original[slot]; // Handles are compared only, never used by Vulkan.
        bool rejected = false;
        try { pipeline.registerEyeTargets(graph, frame, view, plan); }
        catch (const std::logic_error& e) {
            rejected = std::string(e.what()) ==
                "PostProcessPipeline: scene target snapshot is not the committed HDR generation";
        }
        require(rejected, "replaced HDR generation accepted stale attachments");
        for (const auto& name : {names.nameHDRTarget, names.nameDepth}) {
            bool missing = false;
            try { (void)graph.getResourceId(name); }
            catch (const std::runtime_error&) { missing = true; }
            require(missing, "stale HDR generation registered a target");
        }
        view.sceneTargets = current;
        pipeline.registerEyeTargets(graph, frame, view, plan);
        (void)graph.getResourceId(names.nameHDRTarget);
        (void)graph.getResourceId(names.nameDepth);
    }
}

void checkEyeTargetNames(PostProcessPipeline& pipeline, const vk::FrameContext& frame) {
    auto* hdr = pipeline.hdrPass();
    const auto borrow = [](const HDRPass::Target& target) {
        return FrameImageTarget{target.image, target.view};
    };
    FrameViewContext view{};
    view.sceneTargets.extent = hdr->extent();
    view.sceneTargets.colorFormat = hdr->config().hdrFormat;
    view.sceneTargets.depthFormat = hdr->config().depthFormat;
    view.sceneTargets.postReadsDepth = pipeline.requiresSceneDepth();
    view.sceneTargets.color = borrow(hdr->hdrTarget(0, 0));
    view.sceneTargets.depth = borrow(hdr->depthTarget(0, 0));
    view.sceneTargets.opaqueCopy = borrow(hdr->opaqueSceneTarget(0, 0));
    view.sceneTargets.normal = borrow(hdr->normalTarget(0, 0));
    view.sceneTargets.velocity = borrow(hdr->velocityTarget(0, 0));
    FrameViewNames good{};
    good.nameHDRTarget = "Eye_HDR";
    good.nameDepth = "Eye_Depth";
    good.nameOpaqueCopy = "Eye_Copy";
    good.nameNormal = "Eye_Normal";
    good.nameVelocity = "Eye_Velocity";

    using Field = std::string FrameViewNames::*;
    const std::array<Field, 5> fields{&FrameViewNames::nameHDRTarget,
        &FrameViewNames::nameDepth, &FrameViewNames::nameOpaqueCopy,
        &FrameViewNames::nameNormal, &FrameViewNames::nameVelocity};
    const std::array<FrameImageTarget, 5> targets{view.sceneTargets.color,
        view.sceneTargets.depth, view.sceneTargets.opaqueCopy,
        view.sceneTargets.normal, view.sceneTargets.velocity};
    for (const auto& target : targets) require(target.valid(), "fixture target missing");

    for (unsigned mask = 0; mask < 4; ++mask) {
        FrameRenderPlan plan{};
        plan.refractionEnabled = (mask & 1) != 0;
        plan.writeNormalGBuffer = (mask & 2) != 0;
        std::array<bool, 5> enabled{true, true, plan.refractionEnabled,
                                   plan.writeNormalGBuffer, plan.writeNormalGBuffer};
        const auto verifyValid = [&](vk::RenderGraph& graph) {
            view.names = &good;
            pipeline.registerEyeTargets(graph, frame, view, plan);
            for (std::size_t i = 0; i < fields.size(); ++i) {
                if (!enabled[i]) continue;
                const auto aspect = i == 1 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
                const vk::ResourceState initial{VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, aspect};
                const auto id = graph.getResourceId(good.*fields[i]);
                require(graph.registerImage(good.*fields[i], targets[i].image, aspect, initial) == id,
                        "eye target image identity changed");
            }
        };
        const auto expectRejection = [&](FrameViewNames bad) {
            vk::RenderGraph graph(rendererFrameGraphCapacity());
            view.names = &bad;
            bool rejected = false;
            try { pipeline.registerEyeTargets(graph, frame, view, plan); }
            catch (const std::invalid_argument& e) {
                rejected = std::string(e.what()) ==
                    "PostProcessPipeline: eye target names must be nonempty and distinct";
            }
            require(rejected, "invalid eye target names were not rejected");
            bool missing = false;
            try { (void)graph.getResourceId(good.nameHDRTarget); }
            catch (const std::runtime_error&) { missing = true; }
            require(missing, "invalid names registered an earlier eye target");
            verifyValid(graph); // A rejected declaration must permit a clean retry.
        };

        // Exercise later registrations first, so the graph-state assertion
        // detects a preflight accidentally moved after the first registration.
        for (std::size_t i = fields.size(); i-- > 0;) {
            if (!enabled[i]) continue;
            auto bad = good;
            (bad.*fields[i]).clear();
            expectRejection(bad);
            for (std::size_t j = 0; j < i; ++j) {
                if (!enabled[j]) continue;
                bad = good;
                bad.*fields[i] = bad.*fields[j];
                expectRejection(bad);
            }
        }
        // A later conflicting graph binding must not publish earlier targets.
        // Each retry changes the conflicting name because graph vocabulary is
        // deliberately immutable for the duration of a declaration epoch.
        for (std::size_t i = 0; i < fields.size(); ++i) {
            if (!enabled[i]) continue;
            const auto aspect = i == 1 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
            const vk::ResourceState initial{VK_IMAGE_LAYOUT_UNDEFINED,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, aspect};
            const vk::ResourceState conflicting{VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0, aspect};
            for (unsigned conflict = 0; conflict < 3; ++conflict) {
                vk::RenderGraph graph(rendererFrameGraphCapacity());
                const auto buffer = fakeHandle<VkBuffer>(1);
                const auto otherImage = targets[(i + 1) % targets.size()].image;
                const auto existing = conflict == 0
                    ? graph.registerBuffer(good.*fields[i], buffer)
                    : graph.registerImage(good.*fields[i], conflict == 1 ? otherImage : targets[i].image,
                                          aspect, conflict == 1 ? initial : conflicting);
                view.names = &good;
                bool rejected = false;
                try { pipeline.registerEyeTargets(graph, frame, view, plan); }
                catch (const std::logic_error&) { rejected = true; }
                require(rejected, "conflicting graph binding was accepted");
                for (std::size_t j = 0; j < fields.size(); ++j) {
                    if (!enabled[j] || j == i) continue;
                    bool missing = false;
                    try { (void)graph.getResourceId(good.*fields[j]); }
                    catch (const std::runtime_error&) { missing = true; }
                    require(missing, "binding conflict published another eye target");
                }
                const auto unchanged = conflict == 0
                    ? graph.registerBuffer(good.*fields[i], buffer)
                    : graph.registerImage(good.*fields[i], conflict == 1 ? otherImage : targets[i].image,
                                          aspect, conflict == 1 ? initial : conflicting);
                require(unchanged == existing, "binding conflict changed the existing resource");

                auto corrected = good;
                corrected.*fields[i] += "_retry";
                view.names = &corrected;
                pipeline.registerEyeTargets(graph, frame, view, plan);
                for (std::size_t j = 0; j < fields.size(); ++j) {
                    if (enabled[j]) (void)graph.getResourceId(corrected.*fields[j]);
                }
            }
        }
        // Names of absent optional targets are deliberately irrelevant.
        auto unused = good;
        if (!enabled[2]) unused.nameOpaqueCopy.clear();
        if (!enabled[3]) {
            unused.nameNormal = good.nameHDRTarget;
            unused.nameVelocity.clear();
        }
        vk::RenderGraph graph(rendererFrameGraphCapacity());
        if (!enabled[2]) graph.registerBuffer(good.nameOpaqueCopy, fakeHandle<VkBuffer>(2));
        if (!enabled[3]) graph.registerBuffer(good.nameNormal, fakeHandle<VkBuffer>(3));
        view.names = &unused;
        pipeline.registerEyeTargets(graph, frame, view, plan);
    }
}
}

int main() {
    try {
        vk::Context::CreateInfo info;
        info.appName = "CompositeExposureAdmission";
        info.nativeSurfaceMode = vk::NativeSurfaceMode::None;
        vk::Context ctx(info);
        std::cout << "GPU: " << ctx.device().deviceName() << '\n';
        checkHdrConfigAdmission(ctx);
        vk::DescriptorAllocator pool(ctx, 8, {
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8}});
        vk::Image black(ctx, {});
        checkPostProcessLifecycle(ctx, black);
        checkInitializedExposureBindings(ctx, black);
        checkCompositeHdrFormats(ctx, pool, black);
        checkTaaAdmission(ctx, pool, black);
        PostProcessPipeline::Config config{};
        config.framesInFlight = 1;
        config.quality = RenderQuality::basic();
        config.presentationColorFormat = VK_FORMAT_R8G8B8A8_SRGB;
        config.presentationDepthFormat = VK_FORMAT_D32_SFLOAT;
        config.blackStubHDR = &black;
        config.attachments.opaqueSceneCapture = true;
        config.attachments.normalGBuffer = true;
        config.postProcess.autoExposureEnabled = true;
        PostProcessPipeline pipeline(&ctx, &pool, config);
        pipeline.hdrPass()->initialize({16, 16});

        std::array<FrameViewNames, 2> names;
        names[0].nameHDRTarget = "Left_HDRTarget";
        names[0].nameAutoExposure = "Left_AutoExposure";
        names[1].nameHDRTarget = "Right_HDRTarget";
        names[1].nameAutoExposure = "Right_AutoExposure";
        std::array<FrameViewContext, 2> stereo{};
        for (std::uint32_t i = 0; i < stereo.size(); ++i) {
            stereo[i].names = &names[i];
            stereo[i].resourceViewSlot = i;
            stereo[i].viewCount = 2;
        }
        vk::FrameContext frame{};
        frame.deltaSeconds = 1.0 / 72.0;

#if defined(MDOJO_WRAP_DESCRIPTOR_ALLOC)
        // Intercept the first descriptor allocation only while preparing this
        // owner. Both pipelines and slot buffers already exist at that point.
        PostProcessPipeline partial(&ctx, &pool, config);
        auto* partialExposure = partial.autoExposurePass();
        require(partialExposure && !partialExposure->prepared(),
                "partial exposure fixture has no unprepared owner");
        bool injectedFailure = false;
        failNextDescriptorAllocation = true;
        try { partialExposure->prepare(); }
        catch (const vk::VulkanError& e) {
            injectedFailure = e.result() == VK_ERROR_OUT_OF_POOL_MEMORY;
        }
        failNextDescriptorAllocation = false;
        require(injectedFailure, "exposure descriptor failure was not injected");
        require(partialExposure->getExposureBuffer(0) &&
                    partialExposure->getExposureBuffer(0)->handle() != VK_NULL_HANDLE &&
                    partialExposure->getHistogramBuffer(0) &&
                    partialExposure->getHistogramBuffer(0)->handle() != VK_NULL_HANDLE &&
                    !partialExposure->prepared(),
                "partial failure did not leave allocated buffers unready");
        vk::RenderGraph partialGraph(rendererFrameGraphCapacity());
        for (bool enabled : {true, false}) {
            partial.setAutoExposureEnabled(enabled);
            bool preflightRejected = false;
            try { partial.validateExposureFamily(frame, stereo); }
            catch (const std::logic_error& e) {
                preflightRejected = std::string(e.what()) ==
                    "PostProcessPipeline: exposure buffers are not ready";
            }
            require(preflightRejected, "partial exposure preflight was admitted");
            bool rejected = false;
            try { partial.registerExposurePasses(partialGraph, frame, stereo); }
            catch (const std::logic_error& e) {
                rejected = std::string(e.what()) ==
                    "PostProcessPipeline: exposure buffers are not ready";
            }
            require(rejected, "partially prepared exposure was admitted");
            for (const char* name : {"Shared_AutoExposureValue", "Shared_AutoExposureHistogram"}) {
                bool missing = false;
                try { (void)partialGraph.getResourceId(name); }
                catch (const std::runtime_error&) { missing = true; }
                require(missing, "partial exposure failure published a graph resource");
            }
        }
        bool partialRetryRejected = false;
        try { partialExposure->prepare(); }
        catch (const std::logic_error&) { partialRetryRejected = true; }
        require(partialRetryRejected, "partial exposure owner accepted re-preparation");
        partialExposure->cleanup();
        require(!partialExposure->prepared() && !partialExposure->getExposureBuffer(0) &&
                    !partialExposure->getHistogramBuffer(0),
                "partial exposure cleanup did not invalidate its resources");
#endif

        // An owned but unprepared pass must not publish half a family. Keep
        // the same graph for the retry so leaked declarations are observable.
        auto* exposure = pipeline.autoExposurePass();
        require(exposure && !exposure->getExposureBuffer(0) &&
                    !exposure->getHistogramBuffer(0),
                "unprepared exposure buffers unexpectedly exist");
        require(!exposure->getExposureBuffer(1) && !exposure->getHistogramBuffer(1),
                "unprepared out-of-range exposure buffers unexpectedly exist");
        vk::RenderGraph retryGraph(rendererFrameGraphCapacity());
        for (const auto& view : stereo) {
            const auto& target = pipeline.hdrPass()->hdrTarget(frame.frameIndex, view.resourceViewSlot);
            retryGraph.registerImage(view.names->nameHDRTarget, target.image, VK_IMAGE_ASPECT_COLOR_BIT);
        }
        const auto requireMissingResource = [&](const char* name) {
            bool missing = false;
            try { (void)retryGraph.getResourceId(name); }
            catch (const std::runtime_error&) { missing = true; }
            require(missing, "failed exposure admission published a graph resource");
        };
        const auto rejectMissingBuffers = [&] {
            bool preflightRejected = false;
            try { pipeline.validateExposureFamily(frame, stereo); }
            catch (const std::logic_error& e) {
                preflightRejected = std::string(e.what()) ==
                    "PostProcessPipeline: exposure buffers are not ready";
            }
            require(preflightRejected, "missing exposure preflight did not reject");
            bool registrationRejected = false;
            try { pipeline.registerExposurePasses(retryGraph, frame, stereo); }
            catch (const std::logic_error& e) {
                registrationRejected = std::string(e.what()) ==
                    "PostProcessPipeline: exposure buffers are not ready";
            }
            require(registrationRejected, "missing exposure registration did not reject");
            requireMissingResource("Shared_AutoExposureValue");
            requireMissingResource("Shared_AutoExposureHistogram");
        };
        rejectMissingBuffers();
        pipeline.setAutoExposureEnabled(false);
        rejectMissingBuffers(); // A disabled owned pass still supplies its last exposure.
        pipeline.setAutoExposureEnabled(true);
        exposure->prepare();
        require(exposure->getExposureBuffer(0) && exposure->getHistogramBuffer(0),
                "prepared exposure buffers are missing");
        require(exposure->prepared(), "complete exposure owner was not published");
        bool duplicatePrepareRejected = false;
        try { exposure->prepare(); }
        catch (const std::logic_error&) { duplicatePrepareRejected = true; }
        require(duplicatePrepareRejected && exposure->prepared(),
                "duplicate exposure preparation changed the complete owner");
        require(!exposure->getExposureBuffer(1) && !exposure->getHistogramBuffer(1),
                "out-of-range exposure buffers unexpectedly exist");
        pipeline.registerExposurePasses(retryGraph, frame, stereo);
        (void)retryGraph.getResourceId("Shared_AutoExposureValue");
        (void)retryGraph.getResourceId("Shared_AutoExposureHistogram");
        retryGraph.compile();

        checkEyeTargetNames(pipeline, frame);
        require(!pipeline.requiresSceneDepth(), "basic fixture unexpectedly reads scene depth");
        checkCommittedEyeTargets(pipeline, frame);
        auto depthConfig = config;
        depthConfig.postProcess.autoExposureEnabled = false;
        depthConfig.quality.contactShadowsEnabled = true;
        PostProcessPipeline depthPipeline(&ctx, &pool, depthConfig);
        depthPipeline.hdrPass()->initialize({16, 16});
        require(depthPipeline.requiresSceneDepth(), "depth-reading fixture does not read scene depth");
        checkCommittedEyeTargets(depthPipeline, frame);
        checkHdrGenerationReplacement(depthPipeline, frame);
        FrameViewContext mono = stereo[0];
        mono.viewCount = 1;
        const std::span<const FrameViewContext> monoView(&mono, 1);
        pipeline.validateExposureFamily(frame, monoView);
        pipeline.validateExposureFamily(frame, stereo);
        registerValidFamily(pipeline, frame, monoView);
        registerValidFamily(pipeline, frame, stereo);

        constexpr const char* bounded = "PostProcessPipeline: requires a bounded view family";
        constexpr const char* family = "PostProcessPipeline: inconsistent view family";
        constexpr const char* key = "PresentationResourceKey is outside the frame × view contract";
        constexpr const char* metering = "PostProcessPipeline: invalid exposure metering inputs";
        rejectsBeforeGraph<std::invalid_argument>(pipeline, frame, {}, bounded);
        std::array<FrameViewContext, 3> oversized{};
        rejectsBeforeGraph<std::invalid_argument>(pipeline, frame, oversized, bounded);
        auto invalid = stereo;
        invalid[1].resourceViewSlot = 0;
        rejectsBeforeGraph<std::invalid_argument>(pipeline, frame, invalid, family);
        invalid = stereo;
        invalid[1].names = nullptr;
        rejectsBeforeGraph<std::invalid_argument>(pipeline, frame, invalid, family);
        invalid = stereo;
        invalid[1].viewCount = 1;
        rejectsBeforeGraph<std::invalid_argument>(pipeline, frame, invalid, family);
        invalid = stereo;
        invalid[1].resourceViewSlot = 2;
        rejectsBeforeGraph<std::out_of_range>(pipeline, frame, invalid, key);
        auto invalidFrame = frame;
        invalidFrame.frameIndex = 1;
        rejectsBeforeGraph<std::out_of_range>(pipeline, invalidFrame, stereo, key);

        const auto normal = pipeline.runtimeSettings();
        for (const auto [low, high] : std::array<std::pair<float, float>, 6>{{
                 {0.0f, 0.0f}, {2.0f, -2.0f},
                 {std::numeric_limits<float>::quiet_NaN(), 2.0f},
                 {-10.0f, std::numeric_limits<float>::infinity()},
                 {0.0f, std::numeric_limits<float>::denorm_min()},
                 {-std::numeric_limits<float>::max(), std::numeric_limits<float>::max()}}}) {
            auto settings = normal;
            settings.autoExposureMinLogLum = low;
            settings.autoExposureMaxLogLum = high;
            pipeline.setRuntimeSettings(settings);
            rejectsBeforeGraph<std::invalid_argument>(pipeline, frame, stereo, metering);
        }
        pipeline.setRuntimeSettings(normal);
        for (double delta : {-1.0, std::numeric_limits<double>::infinity(),
                             std::numeric_limits<double>::quiet_NaN(),
                             std::numeric_limits<double>::max()}) {
            invalidFrame = frame;
            invalidFrame.deltaSeconds = delta;
            rejectsBeforeGraph<std::invalid_argument>(pipeline, invalidFrame, stereo, metering);
        }

        // Disabled adaptation still publishes the existing exposure buffer, but
        // does not consume enabled-only histogram bounds or frame delta.
        auto disabled = normal;
        disabled.autoExposureEnabled = false;
        disabled.autoExposureMinLogLum = std::numeric_limits<float>::quiet_NaN();
        disabled.autoExposureMaxLogLum = disabled.autoExposureMinLogLum;
        pipeline.setRuntimeSettings(disabled);
        invalidFrame = frame;
        invalidFrame.deltaSeconds = std::numeric_limits<double>::quiet_NaN();
        pipeline.validateExposureFamily(invalidFrame, stereo);
        vk::RenderGraph disabledGraph(rendererFrameGraphCapacity());
        pipeline.registerExposurePasses(disabledGraph, invalidFrame, stereo);
        (void)disabledGraph.getResourceId("Shared_AutoExposureValue");
        bool noHistogram = false;
        try { (void)disabledGraph.getResourceId("Shared_AutoExposureHistogram"); }
        catch (const std::runtime_error&) { noHistogram = true; }
        require(noHistogram, "disabled exposure registered a histogram");
        pipeline.setRuntimeSettings(normal);
        registerValidFamily(pipeline, frame, stereo);

        // A generation constructed without adaptation owns only its neutral
        // exposure buffer and must not create an adaptation owner at runtime.
        config.postProcess.autoExposureEnabled = false;
        PostProcessPipeline neutral(&ctx, &pool, config);
        require(neutral.autoExposurePass() == nullptr, "disabled generation owns exposure pass");
        vk::RenderGraph neutralGraph(rendererFrameGraphCapacity());
        neutral.registerExposurePasses(neutralGraph, frame, monoView);
        (void)neutralGraph.getResourceId("Shared_AutoExposureValue");
        bool reconstructionRequired = false;
        try { neutral.setAutoExposureEnabled(true); }
        catch (const PostProcessSettingsError&) { reconstructionRequired = true; }
        require(reconstructionRequired && !neutral.autoExposureEnabled(),
                "neutral generation enabled an unowned exposure pass");

        exposure->cleanup();
        require(!exposure->prepared() && !exposure->getExposureBuffer(0) && !exposure->getHistogramBuffer(0),
                "cleaned-up exposure buffers unexpectedly exist");
        bool cleanupRetryRejected = false;
        try { exposure->prepare(); }
        catch (const std::logic_error&) { cleanupRetryRejected = true; }
        require(cleanupRetryRejected, "cleaned exposure owner accepted re-preparation");
        rejectsBeforeGraph<std::logic_error>(pipeline, frame, stereo,
            "PostProcessPipeline: exposure buffers are not ready");
        std::cout << "PASS: composite exposure family admission and graph preflight\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
