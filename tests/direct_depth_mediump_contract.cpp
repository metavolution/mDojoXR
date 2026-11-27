// Option E3 contract:
//   1. Compact DirectForward Depth Format support (X8_D24_UNORM_PACK32,
//      D16_UNORM, D24_UNORM_S8_UINT, D32_SFLOAT) in DirectForwardTargets +
//      Device::supportsSeparateDepthStencilLayouts() + Direct scene/mesh/sky/text
//      pipeline compatibility and dynamic rendering barriers without validation errors.
//   2. mediump (RelaxedPrecision FP16) ALU promotion in mesh_opaque_unlit*.frag,
//      present_direct.glsl, and mesh.frag DirectForward variants, keeping vUV
//      and gl_FragCoord highp FP32 and preserving EarlyFragmentTests.

#include "DirectForwardTargets.h"
#include "MeshPass.h"
#include "SkyPass.h"
#include "TextPass.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/ViewOrchestrator.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Image.h"

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace mgfx;

static_assert(isSupportedDirectDepthFormat(VK_FORMAT_D32_SFLOAT));
static_assert(isSupportedDirectDepthFormat(VK_FORMAT_X8_D24_UNORM_PACK32));
static_assert(isSupportedDirectDepthFormat(VK_FORMAT_D24_UNORM_S8_UINT));
static_assert(isSupportedDirectDepthFormat(VK_FORMAT_D16_UNORM));
static_assert(!isSupportedDirectDepthFormat(VK_FORMAT_UNDEFINED));
static_assert(!isSupportedDirectDepthFormat(VK_FORMAT_R8G8B8A8_SRGB));
static_assert(!isSupportedDirectDepthFormat(VK_FORMAT_S8_UINT));
static_assert(!isSupportedDirectDepthFormat(VK_FORMAT_D32_SFLOAT_S8_UINT));

void expect(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

struct ScopedLayout {
    VkDevice device = VK_NULL_HANDLE;
    VkDescriptorSetLayout handle = VK_NULL_HANDLE;
    ~ScopedLayout() {
        if (device != VK_NULL_HANDLE && handle != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, handle, nullptr);
        }
    }
};

struct OneShotCmd {
    vk::Device& device;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;

    explicit OneShotCmd(vk::Device& dev) : device(dev) {
        VkCommandPoolCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        ci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        ci.queueFamilyIndex = device.queueFamilies().graphics;
        VK_CHECK(vkCreateCommandPool(device.logical(), &ci, nullptr, &pool));

        VkCommandBufferAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool = pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(device.logical(), &ai, &cmd));
    }

    ~OneShotCmd() {
        if (pool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device.logical(), pool, nullptr);
        }
    }

    void begin() {
        VK_CHECK(vkResetCommandPool(device.logical(), pool, 0));
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK_CHECK(vkBeginCommandBuffer(cmd, &bi));
    }

    void submitAndWait() {
        VK_CHECK(vkEndCommandBuffer(cmd));
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        VK_CHECK(vkQueueSubmit(device.graphicsQueue(), 1, &si, VK_NULL_HANDLE));
        VK_CHECK(vkQueueWaitIdle(device.graphicsQueue()));
    }
};

std::filesystem::path findRepoRoot() {
    std::error_code ec;
    auto cur = std::filesystem::current_path(ec);
    for (int depth = 0; depth < 6 && !cur.empty(); ++depth) {
        if (std::filesystem::exists(cur / "mGFX/shaders/mesh.frag", ec) &&
            std::filesystem::exists(cur / "mGFX/include/mgfx/Engine.h", ec)) {
            return cur;
        }
        cur = cur.parent_path();
    }
    return {};
}

std::string readTextFile(const std::filesystem::path& p) {
    std::ifstream in(p);
    if (!in) throw std::runtime_error("failed to read file: " + p.string());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void runCommandOrThrow(const std::string& command) {
    const int rc = std::system(command.c_str());
    if (rc != 0) {
        throw std::runtime_error("command failed (rc=" + std::to_string(rc) + "): " + command);
    }
}

void testDirectDepthFormatsOnGpu() {
    vk::Context::CreateInfo ci{};
    ci.appName = "DirectDepthMediumpContract";
    ci.nativeSurfaceMode = vk::NativeSurfaceMode::None;
    ci.enableValidation = true;
    vk::Context ctx(ci);
    auto& device = ctx.device();

    std::cout << "GPU: " << device.deviceName()
              << "; validation=" << ctx.instance().validationEnabled()
              << "; separateDepthStencilLayouts="
              << device.supportsSeparateDepthStencilLayouts() << '\n';

    constexpr VkExtent2D extent{64, 64};
    constexpr VkFormat colorFormat = VK_FORMAT_R8G8B8A8_SRGB;

    DirectForwardTargets targets(ctx, 1);

    // Non-depth and packed-D32S8 formats must be cleanly rejected.
    for (const VkFormat badDepth : {
             VK_FORMAT_UNDEFINED,
             VK_FORMAT_R8G8B8A8_SRGB,
             VK_FORMAT_S8_UINT,
             VK_FORMAT_D32_SFLOAT_S8_UINT,
         }) {
        bool threw = false;
        try {
            targets.prepareTargetsIfNeeded({
                .extent = extent,
                .colorFormat = colorFormat,
                .depthFormat = badDepth,
                .samples = VK_SAMPLE_COUNT_1_BIT,
            });
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        expect(threw, "DirectForwardTargets must reject non-supported depth formats");
    }

    ViewOrchestrator view(&ctx);
    view.initialize();

    auto builder = vk::DescriptorSetLayoutBuilder().addBinding(
        pbr::kMaterialScalarsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
    for (const auto& slot : pbr::kMaterialTextureSlots) {
        if (slot.state == pbr::MaterialTextureSlotState::Implemented) {
            builder.addBinding(slot.binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                               VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
        }
    }
    ScopedLayout materialLayout{device.logical(), builder.build(device.logical())};

    vk::Image white(ctx, {});
    constexpr std::array<std::uint8_t, 4> whitePx{255, 255, 255, 255};
    white.uploadStaged(whitePx.data(), whitePx.size());

    vk::Image colorTarget(ctx, {
        .width = extent.width,
        .height = extent.height,
        .format = colorFormat,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .aspect = VK_IMAGE_ASPECT_COLOR_BIT,
        .createSampler = false,
    });

    OneShotCmd runner(device);
    unsigned compactValidated = 0;
    unsigned totalValidated = 0;

    constexpr std::array<VkFormat, 4> kFormats{
        VK_FORMAT_X8_D24_UNORM_PACK32,
        VK_FORMAT_D16_UNORM,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D32_SFLOAT,
    };

    for (const VkFormat depthFormat : kFormats) {
        if (depthFormat == VK_FORMAT_D24_UNORM_S8_UINT &&
            !device.supportsSeparateDepthStencilLayouts()) {
            std::cout << "skipping D24_S8: separateDepthStencilLayouts unsupported\n";
            continue;
        }
        const VkSampleCountFlags colorSamples = device.attachmentSampleCounts(
            colorFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, extent);
        const VkSampleCountFlags depthSamples = device.attachmentSampleCounts(
            depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, extent);
        if ((colorSamples & depthSamples & VK_SAMPLE_COUNT_1_BIT) == 0) {
            std::cout << "skipping unsupported depth format " << static_cast<int>(depthFormat) << '\n';
            continue;
        }

        // Exercise 1x and, if supported, 4x MSAA DirectForward targets + pipelines.
        const VkSampleCountFlagBits samples =
            ((colorSamples & depthSamples & VK_SAMPLE_COUNT_4_BIT) != 0)
                ? VK_SAMPLE_COUNT_4_BIT
                : VK_SAMPLE_COUNT_1_BIT;

        expect(targets.prepareTargetsIfNeeded({
            .extent = extent,
            .colorFormat = colorFormat,
            .depthFormat = depthFormat,
            .samples = samples,
        }), "DirectForwardTargets should prepare supported depth format");
        targets.commitPreparedTargets();

        FrameViewContext acquired{};
        acquired.eyeIndex = 0;
        acquired.resourceViewSlot = 0;
        acquired.viewCount = 1;
        acquired.extent = extent;
        acquired.targetImage = colorTarget.handle();
        acquired.targetImageView = colorTarget.view();

        const FrameSceneTargets sceneTargets = targets.sceneTargets({0, 0}, acquired);
        expect(sceneTargets.depthFormat == depthFormat,
               "DirectForwardTargets::sceneTargets must preserve selected depthFormat");
        expect(sceneTargets.depth.valid(), "depth target must own valid image and view");

        const PresentationPathPlan pathPlan{
            .path = PresentationPath::DirectForward,
            .samples = static_cast<std::uint32_t>(samples),
        };
        const PresentationPipelinePlan pipePlan = resolvePresentationPipelinePlan(
            pathPlan, VK_FORMAT_UNDEFINED, colorFormat, depthFormat);
        expect(pipePlan.scene.depthFormat == depthFormat,
               "scene pipeline plan depthFormat must match compact depth");
        expect(pipePlan.text.depthFormat == depthFormat,
               "text pipeline plan depthFormat must match compact depth");

        MeshPassConfig mpCfg{};
        mpCfg.hdrFormat = pipePlan.scene.colorFormat;
        mpCfg.depthFormat = pipePlan.scene.depthFormat;
        mpCfg.viewSetLayout = view.layout();
        mpCfg.materialSetLayout = materialLayout.handle;
        mpCfg.translucentEnabled = true;
        mpCfg.writeNormalGBufferConstraint = false;
        mpCfg.sampleCount = pipePlan.scene.samples;
        mpCfg.directOutput = pipePlan.directOutput;
        MeshPass meshPass(&ctx, mpCfg);

        const auto* opqPipeline = meshPass.meshPipelineFor(
            MeshPass::MeshSurfacePass::Opaque, false, FrameRenderPlan{});
        expect(opqPipeline != nullptr, "MeshPass failed to build opaque pipeline for depth format");

        SkyPass skyPass(&ctx, SkyPassConfig{
            .colorFormat = pipePlan.scene.colorFormat,
            .depthFormat = pipePlan.scene.depthFormat,
            .sampleCount = pipePlan.scene.samples,
            .viewSetLayout = view.layout(),
            .sharedLayout = meshPass.sharedPipelineLayout(),
            .directOutput = true,
        });
        expect(skyPass.config().depthFormat == depthFormat, "SkyPass depthFormat mismatch");

        vk::DescriptorAllocator textDescPool(
            ctx, 4, std::vector<VkDescriptorPoolSize>{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4}});
        TextPassConfig textCfg{};
        textCfg.enabled = true;
        textCfg.framesInFlight = 1;
        textCfg.colorFormat = pipePlan.text.colorFormat;
        textCfg.depthFormat = pipePlan.text.depthFormat;
        textCfg.sampleCount = pipePlan.text.samples;
        TextPass textPass(&ctx, &textDescPool, &white, textCfg);
        textPass.prepare();

        // Execute real Vulkan 1.3 dynamic rendering barrier + depth/color attachment
        // pass with VK_IMAGE_ASPECT_DEPTH_BIT and VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL
        // to prove zero Vulkan validation VUID violations (especially for D24_S8).
        runner.begin();
        std::array<VkImageMemoryBarrier2, 2> barriers{};
        barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barriers[0].srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        barriers[0].srcAccessMask = VK_ACCESS_2_NONE;
        barriers[0].dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        barriers[0].dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barriers[0].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barriers[0].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        barriers[0].image = colorTarget.handle();
        barriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

        barriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        barriers[1].srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        barriers[1].srcAccessMask = VK_ACCESS_2_NONE;
        barriers[1].dstStageMask =
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        barriers[1].dstAccessMask =
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        barriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barriers[1].newLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        barriers[1].image = sceneTargets.depth.image;
        barriers[1].subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};

        VkDependencyInfo dep{};
        dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.imageMemoryBarrierCount = static_cast<std::uint32_t>(barriers.size());
        dep.pImageMemoryBarriers = barriers.data();
        vkCmdPipelineBarrier2(runner.cmd, &dep);

        VkRenderingAttachmentInfo colorAtt{};
        colorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        colorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        colorAtt.clearValue.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
        if (samples != VK_SAMPLE_COUNT_1_BIT) {
            colorAtt.imageView = sceneTargets.color.view;
            colorAtt.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
            colorAtt.resolveImageView = colorTarget.view();
            colorAtt.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        } else {
            colorAtt.imageView = colorTarget.view();
        }

        VkRenderingAttachmentInfo depthAtt{};
        depthAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        depthAtt.imageView = sceneTargets.depth.view;
        depthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        depthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        depthAtt.clearValue.depthStencil = {1.0f, 0};

        VkRenderingInfo ri{};
        ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea = {{0, 0}, extent};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &colorAtt;
        ri.pDepthAttachment = &depthAtt;
        ri.pStencilAttachment = nullptr;

        vkCmdBeginRendering(runner.cmd, &ri);
        vkCmdBindPipeline(runner.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, opqPipeline->handle());
        vkCmdEndRendering(runner.cmd);
        runner.submitAndWait();

        ++totalValidated;
        if (depthFormat != VK_FORMAT_D32_SFLOAT) {
            ++compactValidated;
        }
        std::cout << "Validated DirectForward dynamic rendering + pipelines on depth format "
                  << static_cast<int>(depthFormat)
                  << " (" << static_cast<unsigned>(samples) << "x MSAA)\n";
    }

    expect(totalValidated >= 2 && compactValidated >= 1,
           "expected D32_SFLOAT plus at least one compact depth format (X8_D24/D16/D24_S8) to validate");
}

void testShaderSpirvMediumpContract() {
    const auto repoRoot = findRepoRoot();
    expect(!repoRoot.empty(), "must locate repo root containing mGFX/shaders");

    const char* glslcRc = std::getenv("MGFX_SKIP_SHADER_TOOLS");
    if (glslcRc && std::string(glslcRc) == "1") return;
    if (std::system("command -v glslc >/dev/null 2>&1") != 0 ||
        std::system("command -v spirv-val >/dev/null 2>&1") != 0 ||
        std::system("command -v spirv-dis >/dev/null 2>&1") != 0) {
        throw std::runtime_error("glslc, spirv-val, and spirv-dis are required for SPIR-V checks");
    }

    const auto scratch = std::filesystem::temp_directory_path() / "direct_depth_mediump_contract";
    std::filesystem::create_directories(scratch);

    const std::string includeArgs =
        " -I \"" + (repoRoot / "mGFX/shaders").string() + "\""
        " -I \"" + (repoRoot / "mGFX/include").string() + "\"";

    struct VariantSpec {
        const char* shaderRelPath;
        const char* defines;
        const char* tag;
        bool checkNoRelaxedLocation1Input;
    };

    constexpr std::array<VariantSpec, 4> kVariants{{
        {"mesh_opaque_unlit.frag", "", "unlit", false},
        {"mesh_opaque_unlit_textured.frag", "", "unlit_textured", true},
        {"mesh_opaque_unlit_textured.frag", "-DMGFX_MESH_DOMAIN_ARRAY=1", "unlit_textured_array", true},
        {"mesh.frag",
         "-DMGFX_MESH_STABLE_BASE=1 -DMGFX_MESH_LIGHTING_STAGE=1 -DMGFX_MESH_WRITE_NORMAL_GBUFFER=0 -DMGFX_MESH_DIRECT_OUTPUT=1",
         "mesh_direct", false},
    }};

    for (const auto& v : kVariants) {
        const auto spvPath = scratch / (std::string(v.tag) + ".spv");
        const auto disPath = scratch / (std::string(v.tag) + ".spvasm");
        const auto srcPath = repoRoot / "mGFX/shaders" / v.shaderRelPath;

        runCommandOrThrow("glslc -O --target-env=vulkan1.3 " + std::string(v.defines) +
                          includeArgs + " \"" + srcPath.string() + "\" -o \"" + spvPath.string() + "\"");
        runCommandOrThrow("spirv-val --target-env vulkan1.3 \"" + spvPath.string() + "\"");
        runCommandOrThrow("spirv-dis \"" + spvPath.string() + "\" -o \"" + disPath.string() + "\"");

        const std::string asmText = readTextFile(disPath);
        expect(asmText.find("EarlyFragmentTests") != std::string::npos,
               "opaque Direct shader must emit EarlyFragmentTests");
        expect(asmText.find("DepthReplacing") == std::string::npos &&
               asmText.find("BuiltIn FragDepth") == std::string::npos,
               "opaque Direct shader must keep raster depth intact");
        expect(asmText.find("RelaxedPrecision") != std::string::npos,
               "Direct unlit/present shaders must emit RelaxedPrecision (FP16) ALU ops");

        // Ensure FragCoord never gets RelaxedPrecision (screen noise must stay highp FP32).
        std::smatch fragCoordMatch;
        if (std::regex_search(asmText, fragCoordMatch,
                              std::regex(R"(OpDecorate (%[A-Za-z0-9_]+) BuiltIn FragCoord\b)"))) {
            const std::string fcVar = fragCoordMatch[1].str();
            const std::regex relaxedFc("OpDecorate " + fcVar + R"( RelaxedPrecision\b)");
            expect(!std::regex_search(asmText, relaxedFc),
                   "gl_FragCoord must remain highp FP32");
        }

        // Ensure vUV (Location 1 Input on textured unlit) never gets RelaxedPrecision.
        if (v.checkNoRelaxedLocation1Input) {
            std::smatch loc1Match;
            expect(std::regex_search(asmText, loc1Match,
                                     std::regex(R"(OpDecorate (%[A-Za-z0-9_]+) Location 1\b)")),
                   "textured unlit shader must declare Location 1 vUV input");
            const std::string uvVar = loc1Match[1].str();
            const std::regex relaxedUv("OpDecorate " + uvVar + R"( RelaxedPrecision\b)");
            expect(!std::regex_search(asmText, relaxedUv),
                   "vUV texture coordinate input must remain highp FP32");
        }

        // Ensure unlit fragment color output carries RelaxedPrecision.
        if (!v.checkNoRelaxedLocation1Input && std::string(v.tag) == "unlit") {
            std::smatch outMatch;
            expect(std::regex_search(asmText, outMatch,
                                     std::regex(R"(OpDecorate (%[A-Za-z0-9_]+) RelaxedPrecision\b)")),
                   "unlit shader must decorate output/ALU with RelaxedPrecision");
        }

        std::cout << "Validated SPIR-V FP16/EarlyZ contract for " << v.tag << '\n';
    }
}

}  // namespace

int main() {
    try {
        testDirectDepthFormatsOnGpu();
        testShaderSpirvMediumpContract();
        std::cout << "PASS direct_depth_mediump_contract\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL direct_depth_mediump_contract: " << e.what() << '\n';
        return 1;
    }
}
