// Device-free counters around the real PostProcessPass implementation.
#include "PostProcessPass.h"
#include "TextPass.h"
#include "mgfx/PostEffectCatalog.h"
#include "mgfx/PostProcessTimeObservation.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace {
template<class T> T handle(std::uintptr_t n) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>(n);
    else return static_cast<T>(n);
}
void check(bool value, const char* why) { if (!value) throw std::runtime_error(why); }
unsigned layouts = 0, pipelineLayouts = 0, pipelines = 0, sets = 0;
unsigned madePipelines = 0;
unsigned bufferWrites = 0, madeBuffers = 0;
bool failBufferWrite = false;
struct SettingsUpload { VkBuffer buffer; mgfx::pbr::PostProcessSettingsUBO settings; };
std::vector<SettingsUpload> settingsUploads;
unsigned madeImages = 0, liveImages = 0;
int pipelinesBeforeFailure = -1;
bool failImage = false, supportComposedFormat = true, fakeGlyphs = false;
struct DescriptorWrite { VkDescriptorSet set; std::uint32_t binding; VkImageView view; VkBuffer buffer; };
std::vector<DescriptorWrite> detailedWrites;
std::vector<std::pair<VkDescriptorSet, VkImageView>> composedReferences;
std::vector<VkDescriptorSet> freedSets;
std::vector<VkImageView> destroyedImageViews;
unsigned destroyedReferencedImages = 0;
struct Recording {
    VkImageView attachment = VK_NULL_HANDLE;
    VkRect2D area{};
    VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    VkViewport viewport{};
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    mgfx::pbr::PostProcessPushConstantBlock push{};
    unsigned draws = 0, hudDraws = 0;
    bool ended = false;
};
std::vector<Recording> recordings;
unsigned liveSets = 0;
int allocationsBeforeFailure = -1;
bool failPipeline = false, failPipelineLayout = false, failUpload = false;
std::vector<std::string> destroyed;
std::vector<std::pair<VkDescriptorSet, std::uint32_t>> writes;
std::array<std::uint32_t, mgfx::kPostSpecializationCount> lastValues{};
std::vector<std::pair<std::string, std::string>> createdShaderPaths;

void checkArtifacts(const mgfx::PostProcessPass& pass, std::size_t first, std::size_t count) {
    std::vector<std::string> expected;
    for (std::size_t i = first; i < first + count; ++i) {
        expected.push_back(createdShaderPaths.at(i).first);
        expected.push_back(createdShaderPaths.at(i).second);
    }
    std::sort(expected.begin(), expected.end());
    expected.erase(std::unique(expected.begin(), expected.end()), expected.end());
    const auto actual = pass.shaderArtifacts();
    check(actual.pipelineCount == count && actual.paths == expected,
          "committed post requirements differ from constructed pipeline paths");
}
}

namespace mgfx::vk {
VertexInputDescription vertexInputDescription() { return {}; }
DescriptorSetLayoutBuilder& DescriptorSetLayoutBuilder::addBinding(
        std::uint32_t binding, VkDescriptorType type, VkShaderStageFlags stages, std::uint32_t count) {
    VkDescriptorSetLayoutBinding item{}; item.binding = binding; item.descriptorType = type;
    item.descriptorCount = count; item.stageFlags = stages; m_bindings.push_back(item); return *this;
}
VkDescriptorSetLayout DescriptorSetLayoutBuilder::build(VkDevice) const {
    check(m_bindings.size() == 10, "post descriptor ABI changed");
    ++layouts; return ::handle<VkDescriptorSetLayout>(10);
}
VkPipelineLayout createPipelineLayout(VkDevice, std::span<const VkDescriptorSetLayout> input,
                                      std::uint32_t, VkShaderStageFlags) {
    check(input.size() == 1 && input[0] != VK_NULL_HANDLE, "pipeline layout lacks descriptor layout");
    if (failPipelineLayout) throw std::runtime_error("injected pipeline layout failure");
    ++pipelineLayouts; return ::handle<VkPipelineLayout>(11);
}
DescriptorAllocator::DescriptorAllocator(Context& context, std::uint32_t,
        const std::vector<VkDescriptorPoolSize>&) : m_ctx(&context) {}
DescriptorAllocator::~DescriptorAllocator() = default;
VkDescriptorSet DescriptorAllocator::allocate(VkDescriptorSetLayout) {
    if (allocationsBeforeFailure == 0) throw std::runtime_error("injected set allocation failure");
    if (allocationsBeforeFailure > 0) --allocationsBeforeFailure;
    ++liveSets;
    return ::handle<VkDescriptorSet>(20 + ++sets);
}
void DescriptorAllocator::free(VkDescriptorSet set) noexcept {
    if (set == VK_NULL_HANDLE || liveSets == 0) std::abort();
    freedSets.push_back(set);
    std::erase_if(composedReferences, [set](const auto& ref) { return ref.first == set; });
    --liveSets;
}
Pipeline::Pipeline(Context& ctx, const CreateInfo& info) : m_ctx(&ctx), m_pipelineLayout(info.sharedLayout) {
    check(info.sharedLayout != VK_NULL_HANDLE, "post pipeline did not borrow its layout");
    check(info.retainShaderContentIdentity, "post pipeline did not retain module identities");
    const auto* spec = info.fragmentSpecializationInfo;
    check(spec && spec->mapEntryCount == kPostSpecializationCount &&
          spec->dataSize == sizeof(lastValues), "post specialization shape changed");
    const auto* values = static_cast<const std::uint32_t*>(spec->pData);
    for (std::size_t i = 0; i < lastValues.size(); ++i) {
        check(spec->pMapEntries[i].constantID == i &&
              spec->pMapEntries[i].offset == i * sizeof(std::uint32_t), "post specialization id changed");
        lastValues[i] = values[i];
    }
    check(info.fragmentShaderPath == (lastValues[69] == 2
          ? "shaders/post_fxaa_resolve.frag.spv" : "shaders/post.frag.spv"),
          "post stage selected the wrong fragment shader module");
    if (failPipeline || pipelinesBeforeFailure == 0) throw std::runtime_error("injected pipeline failure");
    if (pipelinesBeforeFailure > 0) --pipelinesBeforeFailure;
    createdShaderPaths.emplace_back(info.vertexShaderPath, info.fragmentShaderPath);
    ++pipelines; m_pipeline = ::handle<VkPipeline>(30 + ++madePipelines);
    m_shaderContentIdentity.vertex.byteCount = 4;
    m_shaderContentIdentity.fragment.byteCount = 8;
    m_shaderContentIdentity.vertex.sha256[0] = static_cast<std::uint8_t>(madePipelines);
    m_shaderContentIdentity.fragment.sha256[0] = static_cast<std::uint8_t>(madePipelines + 1);
}
Pipeline::~Pipeline() { if (m_pipeline) { --pipelines; destroyed.push_back("pipeline"); } }
Buffer::Buffer(Context& ctx, VkDeviceSize size, VkBufferUsageFlags usage, BufferLocation loc, bool)
    : m_ctx(&ctx), m_buffer(::handle<VkBuffer>(4000 + ++madeBuffers)), m_size(size), m_usage(usage), m_location(loc),
      m_mapped(std::malloc(static_cast<std::size_t>(size))) { if (!m_mapped) throw std::bad_alloc(); }
Buffer::~Buffer() { std::free(m_mapped); }
void Buffer::write(const void* data, VkDeviceSize size, VkDeviceSize offset) {
    check(offset + size <= m_size, "buffer write exceeds fixture allocation");
    if (failBufferWrite) throw std::runtime_error("injected settings write failure");
    ++bufferWrites;
    std::memcpy(static_cast<char*>(m_mapped) + offset, data, static_cast<std::size_t>(size));
    if (size == sizeof(mgfx::pbr::PostProcessSettingsUBO)) {
        SettingsUpload upload{};
        upload.buffer = m_buffer;
        std::memcpy(&upload.settings, data, sizeof(upload.settings));
        settingsUploads.push_back(upload);
    }
}
Image::Image(Context& ctx, const CreateInfo& info) : m_ctx(&ctx), m_info(info) {
    if (failImage) throw std::runtime_error("injected image failure");
    ++liveImages;
    const auto id = 1000 + 3 * ++madeImages;
    m_image = ::handle<VkImage>(id); m_view = ::handle<VkImageView>(id + 1);
    m_sampler = ::handle<VkSampler>(id + 2);
}
Image::~Image() {
    if (std::any_of(composedReferences.begin(), composedReferences.end(),
                    [this](const auto& ref) { return ref.second == m_view; }))
        ++destroyedReferencedImages;
    destroyedImageViews.push_back(m_view);
    --liveImages;
}
FontAtlas::~FontAtlas() = default;
void Image::uploadStaged(const void*, VkDeviceSize) { if (failUpload) throw std::runtime_error("injected upload failure"); }
}
namespace mgfx {
TextPass::TextPass(vk::Context*, vk::DescriptorAllocator*, vk::Image*, const TextPassConfig&) {}
TextPass::~TextPass() = default;
void TextPass::prepare() {}
void TextPass::cleanup() {}
void TextPass::execute(const vk::FrameContext&) {}
void TextPass::validate(std::vector<std::string>&) const {}
bool TextPass::hasGlyphs(std::uint32_t) const { return fakeGlyphs; }
void TextPass::recordCommands(VkCommandBuffer, std::uint32_t, VkExtent2D extent, VkOffset2D offset,
                              bool, std::uint32_t eye, bool sameDesktopTarget) const {
    check(!recordings.empty() && recordings.back().draws == 1 && !recordings.back().ended,
          "HUD was not recorded after fullscreen draw in its rendering scope");
    check(extent.width == 640 && extent.height == 480 && offset.x == 800 &&
          eye == 1 && sameDesktopTarget, "HUD lost the prepared eye or target coordinates");
    ++recordings.back().hudDraws;
}
}

extern "C" {
VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout, const VkAllocationCallbacks*) {
    --layouts; destroyed.push_back("descriptor-layout");
}
VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineLayout(VkDevice, VkPipelineLayout, const VkAllocationCallbacks*) {
    --pipelineLayouts; destroyed.push_back("pipeline-layout");
}
VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, std::uint32_t count,
        const VkWriteDescriptorSet* input, std::uint32_t, const VkCopyDescriptorSet*) {
    for (std::uint32_t i = 0; i < count; ++i) {
        writes.emplace_back(input[i].dstSet, input[i].dstBinding);
        detailedWrites.push_back({input[i].dstSet, input[i].dstBinding,
            input[i].pImageInfo ? input[i].pImageInfo->imageView : VK_NULL_HANDLE,
            input[i].pBufferInfo ? input[i].pBufferInfo->buffer : VK_NULL_HANDLE});
        if (input[i].dstBinding == mgfx::pbr::kPostComposedBinding && input[i].pImageInfo) {
            std::erase_if(composedReferences, [&](const auto& ref) { return ref.first == input[i].dstSet; });
            composedReferences.emplace_back(input[i].dstSet, input[i].pImageInfo->imageView);
        }
    }
}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(
        VkPhysicalDevice, VkFormat format, VkFormatProperties* properties) {
    check(format == VK_FORMAT_R16G16B16A16_SFLOAT, "unexpected composed format query");
    *properties = {};
    if (supportComposedFormat) properties->optimalTilingFeatures = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
}
VKAPI_ATTR void VKAPI_CALL vkCmdBeginRendering(VkCommandBuffer, const VkRenderingInfo* info) {
    check(info->colorAttachmentCount == 1 && info->pColorAttachments, "missing color attachment");
    recordings.emplace_back();
    auto& r = recordings.back(); r.attachment = info->pColorAttachments[0].imageView;
    r.area = info->renderArea; r.load = info->pColorAttachments[0].loadOp;
}
VKAPI_ATTR void VKAPI_CALL vkCmdEndRendering(VkCommandBuffer) { recordings.back().ended = true; }
VKAPI_ATTR void VKAPI_CALL vkCmdSetViewport(VkCommandBuffer, std::uint32_t, std::uint32_t count, const VkViewport* viewport) {
    check(count == 1, "unexpected viewport count"); recordings.back().viewport = *viewport;
}
VKAPI_ATTR void VKAPI_CALL vkCmdSetScissor(VkCommandBuffer, std::uint32_t, std::uint32_t, const VkRect2D*) {}
VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline pipeline) {
    recordings.back().pipeline = pipeline;
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout,
        std::uint32_t, std::uint32_t count, const VkDescriptorSet* set, std::uint32_t, const std::uint32_t*) {
    check(count == 1, "unexpected set count"); recordings.back().set = *set;
}
VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags,
        std::uint32_t offset, std::uint32_t size, const void* data) {
    check(offset == 0 && size == sizeof(recordings.back().push), "unexpected post push constants");
    std::memcpy(&recordings.back().push, data, size);
}
VKAPI_ATTR void VKAPI_CALL vkCmdDraw(VkCommandBuffer, std::uint32_t vertices, std::uint32_t instances,
        std::uint32_t, std::uint32_t) {
    check(vertices == 3 && instances == 1, "unexpected fullscreen draw"); ++recordings.back().draws;
}
}

int main() {
    using namespace mgfx;
    vk::Context context;
    vk::DescriptorAllocator descriptors(context, 0, {});
    RenderQuality quality{}; quality.antialiasingFXAA = true;
    quality.colorGradingEnabled = true;
    quality.sharpeningEnabled = true;
    {
        PostProcessPass pass(&context, &descriptors, 1, VK_FORMAT_R8G8B8A8_SRGB, quality);
        checkArtifacts(pass, createdShaderPaths.size(), 0);
        const auto initialPaths = createdShaderPaths.size();
        pass.prepare();
        checkArtifacts(pass, initialPaths, 1);
        check(layouts == 1 && pipelineLayouts == 1 && pipelines == 1 && madePipelines == 1,
              "initial preparation made more than one pipeline/layout family");
        check(lastValues[1] == 1 && lastValues[13] == 1 && lastValues[64] == 1 &&
              lastValues[67] == 0 && lastValues[68] == 0,
              "SRGB pipeline lost admitted effects or enabled excluded effects/conversion");
        const auto layout = pass.setLayout();
        vk::Buffer buffer(context, 4096, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::BufferLocation::HostVisible);
        pass.initDescriptors({&buffer, &buffer}, {&buffer});
        FrameViewContext view{}; view.targetImageView = ::handle<VkImageView>(62);
        view.extent = {800, 600}; view.targetGeneration = 9;
        pbr::PostProcessPushConstantBlock push{}; push.exposure = 1.5f; push.curveId = 3;
        push.bloomStrength = 0.2f; push.vignetteInner = 0.4f;
        pbr::PostProcessSettingsUBO settings{}; settings.fxaaStrength = 0.8f;
        settings.fxaaEdgeThreshold = 0.15f; settings.fxaaSubpix = 0.7f;
        const auto imagesBeforeLegacyView = madeImages;
        pass.beginFrame(0); pass.prepareView({0, 0}, view, push, settings);
        check(pass.composedTarget({0, 0}) == nullptr && madeImages == imagesBeforeLegacyView && liveSets == 2,
              "legacy inline FXAA allocated composed-AA resources");
        pass.recordExposureInputs({0, 0}, false, -10.0f, 2.0f, true);
        auto display = pass.recordedDisplayCore({0, 0}, 9);
        check(display.targetGeneration == 9 && display.manualExposure == 1.5f &&
              display.toneMapCurveId == 3 && display.bloomStrength == 0.2f &&
              display.vignetteInner == 0.4f && display.fxaaStrength == 0.8f &&
              display.fxaaEdgeThreshold == 0.15f && display.fxaaSubpix == 0.7f &&
              !display.autoExposureEnabled && display.autoExposureMinLogLum == -10.0f,
              "prepared display inputs did not survive observation");
        check(pass.recordedDisplayCore({0, 0}, 10).targetGeneration == 0 &&
              pass.recordedOutputEncoding({0, 0}, 10).targetGeneration == 0,
              "stale generation was observed");
        pass.recordExposureInputs({0, 0}, false, -10.0f, 2.0f, false);
        check(pass.recordedDisplayCore({0, 0}, 9).targetGeneration == 0,
              "unknown retained GPU exposure was reported as fixed");
        pass.recordExposureInputs({0, 0}, false, -10.0f, 2.0f, true);
        auto original = pass.recordedOutputEncoding({0, 0}, 9);
        check(original.targetGeneration == 9 && original.nativeColorFormat == VK_FORMAT_R8G8B8A8_SRGB &&
              original.attachmentSrgbEncodeKnown && original.attachmentSrgbEncode && !original.shaderSrgbEncode &&
              original.finalPostShaders.valid() && original.finalPostShaders.vertex.sha256[0] == madePipelines &&
              original.finalSpecialization.valid() && (original.finalSpecialization.enabledEffects0To63 & 2U) &&
              (original.finalSpecialization.enabledEffects64To67 & 1U) && !original.composedImageAa,
              "active SRGB pipeline observation differs from constructed owner");
        check(sets == 2 && liveSets == 2, "extra post descriptor sets were allocated");
        bool duplicateRejected = false;
        try { pass.initDescriptors({&buffer, &buffer}, {&buffer}); }
        catch (const std::logic_error&) { duplicateRejected = true; }
        check(duplicateRejected && sets == 2 && liveSets == 2,
              "duplicate initialization replaced live descriptor sets");
        writes.clear();
        pass.updateHdrDescriptor(0, 0, ::handle<VkImageView>(60), ::handle<VkSampler>(61));
        check(writes.size() == 2 && writes[0].first == writes[1].first &&
              writes[0].second == pbr::kPostHdrBinding && writes[1].second == pbr::kPostComposedBinding,
              "post HDR and composed alias bindings diverged");
        pass.updateHdrDescriptor(0, 0, ::handle<VkImageView>(60), ::handle<VkSampler>(61));
        check(writes.size() == 2, "unchanged HDR descriptor was rewritten");
        failPipeline = true;
        bool rejected = false;
        try { pass.prepareColorFormat(VK_FORMAT_R8G8B8A8_UNORM); }
        catch (const std::runtime_error&) { rejected = true; }
        failPipeline = false;
        check(rejected && pipelines == 1 && layouts == 1 && pipelineLayouts == 1 && pass.setLayout() == layout,
              "failed format candidate disturbed active ownership");
        checkArtifacts(pass, initialPaths, 1);
        check(pass.recordedOutputEncoding({0, 0}, 9).finalPostShaders.vertex.sha256[0] ==
              original.finalPostShaders.vertex.sha256[0] &&
              !pass.recordedOutputEncoding({0, 0}, 9).finalSpecialization.softwareSrgbEncode,
              "failed format candidate changed active observation");
        pass.prepareColorFormat(VK_FORMAT_R8G8B8A8_UNORM);
        checkArtifacts(pass, initialPaths, 1);
        check(pipelines == 2 && lastValues[68] == 1 && pass.setLayout() == layout,
              "UNORM candidate was not isolated or lacks software conversion");
        check(pass.recordedOutputEncoding({0, 0}, 9).finalPostShaders.vertex.sha256[0] ==
              original.finalPostShaders.vertex.sha256[0] &&
              !pass.recordedOutputEncoding({0, 0}, 9).shaderSrgbEncode,
              "uncommitted format candidate replaced active observation");
        pass.discardPreparedColorFormat();
        checkArtifacts(pass, initialPaths, 1);
        check(pipelines == 1, "discard retained candidate pipeline");
        check(!pass.recordedOutputEncoding({0, 0}, 9).finalSpecialization.softwareSrgbEncode,
              "discard changed active specialization");
        const auto committedPaths = createdShaderPaths.size();
        pass.prepareColorFormat(VK_FORMAT_R8G8B8A8_UNORM);
        pass.commitPreparedColorFormat();
        checkArtifacts(pass, committedPaths, 1);
        const auto committed = pass.recordedOutputEncoding({0, 0}, 9);
        check(committed.nativeColorFormat == VK_FORMAT_R8G8B8A8_UNORM && committed.shaderSrgbEncode &&
              !committed.attachmentSrgbEncode && committed.finalSpecialization.softwareSrgbEncode &&
              committed.finalPostShaders.vertex.sha256[0] != original.finalPostShaders.vertex.sha256[0],
              "format commit did not publish the selected pipeline's identity and specialization");
        check(pipelines == 1 && layouts == 1 && pipelineLayouts == 1 && pass.setLayout() == layout,
              "format commit did not preserve its layout or replace one pipeline");
        destroyed.clear();
    }
    check(pipelines == 0 && pipelineLayouts == 0 && layouts == 0 && liveSets == 0 &&
          destroyed == std::vector<std::string>{"pipeline", "pipeline-layout", "descriptor-layout"},
          "post teardown order or ownership changed");
    {
        PostProcessPass pass(&context, &descriptors, 1, VK_FORMAT_R8G8B8A8_SRGB, quality);
        pass.prepare();
        vk::Buffer buffer(context, 4096, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::BufferLocation::HostVisible);
        const auto previousSets = sets;
        bool invalidRejected = false;
        try { pass.initDescriptors({&buffer, nullptr}, {&buffer}); }
        catch (const std::invalid_argument&) { invalidRejected = true; }
        check(invalidRejected && sets == previousSets,
              "invalid descriptor input allocated partial sets");
        allocationsBeforeFailure = 1;
        bool rejected = false;
        try { pass.initDescriptors({&buffer, &buffer}, {&buffer}); }
        catch (const std::runtime_error&) { rejected = true; }
        check(rejected && liveSets == 0 && pass.descriptorSets().empty(),
              "failed descriptor initialization leaked shared-pool capacity");
        allocationsBeforeFailure = -1;
        pass.initDescriptors({&buffer, &buffer}, {&buffer});
        check(liveSets == 2, "descriptor initialization could not retry after rollback");
        pass.cleanup();
        pass.cleanup();
        check(liveSets == 0, "descriptor cleanup is not idempotent");
    }
    {
        // The production composition policy canonicalizes each eye before the
        // real pass compares and uploads its complete 896-byte settings block.
        static_assert(sizeof(pbr::PostProcessSettingsUBO) == 896);
        PostProcessPass pass(&context, &descriptors, 1, VK_FORMAT_R8G8B8A8_SRGB, quality);
        pass.prepare();
        vk::Buffer buffer(context, 4096, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::BufferLocation::HostVisible);
        pass.initDescriptors({&buffer, &buffer}, {&buffer});
        FrameViewContext view{}; view.targetImageView = ::handle<VkImageView>(62);
        view.extent = {800, 600}; view.targetGeneration = 9;
        pbr::PostProcessPushConstantBlock push{};
        pbr::PostProcessSettingsUBO settings{};
        auto staticWeather = observePostProcessWeatherTime(0.0f, 0.0f, 0.01f);
        auto rain = observePostProcessWeatherTime(0.1f, 0.0f, 0.0f);
        auto prepare = [&](std::uint32_t slot, float time, PostProcessTimeObservation observation) {
            settings.time = requiresPostProcessTime(false, observation) ? time : 0.0f;
            view.resourceViewSlot = slot;
            pass.prepareView({0, slot}, view, push, settings);
        };
        unsigned base = bufferWrites;
        pass.beginFrame(0); prepare(0, 1.0f, staticWeather); prepare(1, 1.0f, staticWeather);
        check(bufferWrites == base + 2, "initial settings must write each slot");
        pass.beginFrame(0); prepare(0, 2.0f, staticWeather); prepare(1, 2.0f, staticWeather);
        check(bufferWrites == base + 2, "static weather advanced settings uploads");
        pass.beginFrame(0); prepare(0, 3.0f, rain); prepare(1, 3.0f, staticWeather);
        check(bufferWrites == base + 3, "weather in one eye must update only its slot");
        pass.beginFrame(0); prepare(0, 4.0f, rain); prepare(1, 4.0f, staticWeather);
        check(bufferWrites == base + 4, "animated weather did not advance its settings");
        pass.beginFrame(0); prepare(0, 5.0f, staticWeather); prepare(1, 5.0f, staticWeather);
        check(bufferWrites == base + 5, "animation off must restore canonical zero once");
        pass.beginFrame(0); prepare(0, 6.0f, staticWeather); prepare(1, 6.0f, staticWeather);
        check(bufferWrites == base + 5, "canonical zero should remain stable");
        settings.fxaaStrength = 0.75f;
        pass.beginFrame(0); prepare(0, 7.0f, staticWeather); prepare(1, 7.0f, staticWeather);
        check(bufferWrites == base + 7, "other tuning changes must update each slot");

        // Inspect the actual uploads, not just counters: each eye keeps its own
        // fog setting and buffer even when all other tuning bytes match.
        settings.fogMode = 1;
        pass.beginFrame(0); prepare(0, 8.0f, staticWeather);
        const auto leftUpload = settingsUploads.back();
        settings.fogMode = 2;
        prepare(1, 8.0f, staticWeather);
        const auto rightUpload = settingsUploads.back();
        check(leftUpload.buffer != rightUpload.buffer &&
              leftUpload.settings.fogMode == 1 && rightUpload.settings.fogMode == 2,
              "per-eye settings lost their independent buffers or fog values");
        base = bufferWrites;
        pass.beginFrame(0);
        settings.fogMode = 1; prepare(0, 9.0f, staticWeather);
        settings.fogMode = 2; prepare(1, 9.0f, staticWeather);
        check(bufferWrites == base, "per-eye caches did not retain distinct unchanged settings");

        // A failed write must not publish a cache hit or a prepared view. The
        // same call can retry, while the other eye still skips its unchanged UBO.
        pass.beginFrame(0);
        settings.fogMode = 1;
        settings.fxaaStrength = 0.5f;
        failBufferWrite = true;
        bool writeRejected = false;
        try { prepare(0, 10.0f, staticWeather); }
        catch (const std::runtime_error&) { writeRejected = true; }
        failBufferWrite = false;
        bool unprepared = false;
        try { (void)pass.recordedOutputEncoding({0, 0}, view.targetGeneration); }
        catch (const std::logic_error&) { unprepared = true; }
        check(writeRejected && unprepared && bufferWrites == base,
              "failed settings write published a view or changed write accounting");
        prepare(0, 10.0f, staticWeather);
        check(bufferWrites == base + 1 && settingsUploads.back().buffer == leftUpload.buffer &&
              settingsUploads.back().settings.fxaaStrength == 0.5f,
              "failed settings write poisoned the slot cache or retry");
        settings.fogMode = 2; settings.fxaaStrength = 0.75f;
        prepare(1, 10.0f, staticWeather);
        check(bufferWrites == base + 1, "retry invalidated another eye's settings cache");

        // Reusing the same pass after teardown must start with invalid caches,
        // even when the newly allocated buffers receive byte-identical settings.
        pass.cleanup();
        pass.prepare();
        pass.initDescriptors({&buffer, &buffer}, {&buffer});
        pass.beginFrame(0);
        prepare(0, 11.0f, staticWeather); prepare(1, 11.0f, staticWeather);
        check(bufferWrites == base + 3, "new buffers inherited a retired generation's valid cache");
    }
    {
        // Optional AA creates output-sized images and descriptor sets only in
        // retired frame/view slots which actually select a nonzero strength.
        auto composedQuality = quality;
        composedQuality.composedImageFXAA = true;
        PostProcessPass pass(&context, &descriptors, 2, VK_FORMAT_R8G8B8A8_SRGB, composedQuality);
        const auto initialPaths = createdShaderPaths.size();
        pass.prepare();
        checkArtifacts(pass, initialPaths, 3);
        check(pipelines == 3, "composed recipe lacks its three pipeline stages");
        vk::Buffer buffer(context, 4096, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::BufferLocation::HostVisible);
        pass.initDescriptors({&buffer, &buffer, &buffer, &buffer}, {&buffer, &buffer});
        const auto baseSets = liveSets;
        const auto baseImages = madeImages;
        const auto baseLiveImages = liveImages;
        check(baseSets == 4, "composed descriptor allocated before selected view");
        FrameViewContext left{}; left.targetImageView = ::handle<VkImageView>(62);
        left.extent = {800, 600}; left.targetGeneration = 9;
        FrameViewContext right = left; right.resourceViewSlot = 1; right.eyeIndex = 1;
        right.extent = {640, 480}; right.offset = {800, 0};
        pbr::PostProcessPushConstantBlock push{}; push.exposure = 1.5f;
        pbr::PostProcessSettingsUBO settings{};
        pass.beginFrame(0); pass.prepareView({0, 0}, left, push, settings);
        check(!pass.composedTarget({0, 0}) && liveSets == baseSets && madeImages == baseImages,
              "zero-strength view allocated AA resources");
        check(!pass.recordedOutputEncoding({0, 0}, 9).composedImageAa,
              "zero-strength view did not use direct output");
        settings.fxaaStrength = 0.8f;
        detailedWrites.clear();
        pass.beginFrame(0); pass.prepareView({0, 0}, left, push, settings);
        const auto* leftImage = pass.composedTarget({0, 0});
        check(leftImage && leftImage->width() == 800 && leftImage->height() == 600 &&
              leftImage->format() == VK_FORMAT_R16G16B16A16_SFLOAT &&
              leftImage->usage() == (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT) &&
              leftImage->samples() == VK_SAMPLE_COUNT_1_BIT && liveSets == baseSets + 1 &&
              madeImages == baseImages + 1, "left view AA resource contract differs");
        check(detailedWrites.size() == 2 && detailedWrites[0].binding == pbr::kPostComposedBinding &&
              detailedWrites[0].view == leftImage->view() &&
              detailedWrites[1].binding == pbr::kPostSettingsBinding &&
              detailedWrites[0].set == detailedWrites[1].set &&
              detailedWrites[0].set != pass.descriptorSet(0, 0),
              "resolve set does not bind its image and private settings separately");
        const auto leftHandle = leftImage->handle();
        const auto leftView = leftImage->view();
        const auto leftSet = detailedWrites[0].set;
        const auto leftSettingsBuffer = detailedWrites[1].buffer;
        settings.fxaaStrength = 0.3f;
        pass.recordExposureInputs({0, 0}, false, -10.0f, 2.0f, true);
        check(pass.recordedDisplayCore({0, 0}, 9).fxaaStrength == 0.8f,
              "prepared view followed mutable caller settings");
        pass.prepareView({0, 1}, right, push, settings);
        const auto* rightImage = pass.composedTarget({0, 1});
        check(rightImage && rightImage->handle() != leftHandle && rightImage->width() == 640 &&
              rightImage->height() == 480 && liveSets == baseSets + 2,
              "right eye did not get an independently sized AA image");
        const auto rightHandle = rightImage->handle();
        check(detailedWrites.size() == 4 && detailedWrites[2].set != leftSet &&
              detailedWrites[2].binding == pbr::kPostComposedBinding &&
              detailedWrites[2].view == rightImage->view() &&
              detailedWrites[3].binding == pbr::kPostSettingsBinding &&
              detailedWrites[3].buffer != leftSettingsBuffer,
              "right view did not bind its own resolve settings and image");
        const auto rightSet = detailedWrites[2].set;
        const auto rightView = rightImage->view();
        auto original = pass.recordedOutputEncoding({0, 0}, 9);
        check(original.composedImageAa && original.finalSpecialization.postStage == 2 &&
              original.compositionSpecialization.postStage == 1 &&
              original.finalPostShaders.valid() && original.compositionShaders.valid() &&
              !original.shaderSrgbEncode && original.attachmentSrgbEncode,
              "composed pipeline identity or transfer observation is wrong");
        recordings.clear();
        const auto cmd = ::handle<VkCommandBuffer>(90);
        TextPass fakeText(&context, &descriptors, nullptr, {});
        fakeGlyphs = true;
        pass.executeCompositionView(cmd, {0, 1});
        pass.executeView(cmd, {0, 1}, &fakeText);
        fakeGlyphs = false;
        check(recordings.size() == 2 && recordings[0].attachment == rightImage->view() &&
              recordings[0].area.offset.x == 0 && recordings[0].viewport.x == 0 &&
              recordings[0].push.viewportOrigin.x == 0 && recordings[0].draws == 1 &&
              recordings[0].set == pass.descriptorSet(0, 1) && recordings[0].hudDraws == 0 &&
              recordings[0].ended,
              "composition did not record on the local zero-origin image");
        check(recordings[1].attachment == right.targetImageView && recordings[1].area.offset.x == 800 &&
              recordings[1].viewport.x == 800 && recordings[1].push.viewportOrigin.x == 800 &&
              recordings[1].load == VK_ATTACHMENT_LOAD_OP_LOAD && recordings[1].draws == 1 &&
              recordings[1].set != recordings[0].set && recordings[1].pipeline != recordings[0].pipeline &&
              recordings[1].hudDraws == 1 && recordings[1].ended,
              "resolve did not preserve the SBS target offset and prior region");
        vk::FrameContext standalone{}; standalone.frameIndex = 0;
        standalone.swapchainImageView = left.targetImageView; standalone.extent = left.extent;
        standalone.cmd = cmd;
        bool standaloneRejected = false;
        const auto beforeStandalone = recordings.size();
        try { pass.execute(standalone); } catch (const std::logic_error&) { standaloneRejected = true; }
        check(standaloneRejected && recordings.size() == beforeStandalone,
              "standalone execute read the unwritten composed image");
        const auto initialImages = madeImages;
        const auto initialSets = sets;
        pass.beginFrame(0); pass.prepareView({0, 0}, left, push, settings);
        pass.prepareView({0, 1}, right, push, settings);
        check(pass.composedTarget({0, 0})->handle() == leftHandle &&
              pass.composedTarget({0, 1})->handle() == rightHandle &&
              madeImages == initialImages && sets == initialSets,
              "unchanged output shape did not reuse per-view owners");
        auto resized = left; resized.extent.width = 900;
        pass.beginFrame(0); failImage = true;
        bool refused = false;
        try { pass.prepareView({0, 0}, resized, push, settings); }
        catch (const std::runtime_error&) { refused = true; }
        failImage = false;
        check(refused && liveSets == baseSets + 2, "failed resize changed descriptor ownership");
        pass.prepareView({0, 0}, left, push, settings);
        check(pass.composedTarget({0, 0})->handle() == leftHandle &&
              pass.composedTarget({0, 0})->view() == leftView,
              "failed resize did not retain old image");
        recordings.clear(); pass.executeView(cmd, {0, 0});
        check(recordings.back().set == leftSet, "failed resize lost the old resolve set");
        pass.beginFrame(0); detailedWrites.clear(); pass.prepareView({0, 0}, resized, push, settings);
        check(pass.composedTarget({0, 0})->handle() != leftHandle &&
              pass.composedTarget({0, 0})->width() == 900 &&
              detailedWrites.size() == 2 && detailedWrites[0].set == leftSet &&
              detailedWrites[0].view == pass.composedTarget({0, 0})->view(),
              "resize did not publish the image and descriptor as a pair");
        const auto resizedHandle = pass.composedTarget({0, 0})->handle();
        const auto resizedView = pass.composedTarget({0, 0})->view();
        pass.prepareView({0, 1}, right, push, settings);
        check(pass.composedTarget({0, 1})->handle() == rightHandle,
              "resizing one view replaced the other view");
        pass.beginFrame(1); allocationsBeforeFailure = 0; refused = false;
        try { pass.prepareView({1, 0}, left, push, settings); }
        catch (const std::runtime_error&) { refused = true; }
        allocationsBeforeFailure = -1;
        check(refused && liveSets == baseSets + 2 && liveImages == baseLiveImages + 2 &&
              pass.composedTarget({0, 0})->handle() == resizedHandle &&
              pass.composedTarget({0, 1})->handle() == rightHandle,
              "failed resolve set allocation leaked candidate image or set");
        detailedWrites.clear();
        pass.prepareView({1, 0}, left, push, settings);
        check(pass.composedTarget({1, 0}) && liveSets == baseSets + 3 && detailedWrites.size() == 2,
              "slot could not retry after failed descriptor allocation");
        const auto frameOneSet = detailedWrites[0].set;
        const auto frameOneView = pass.composedTarget({1, 0})->view();
        original = pass.recordedOutputEncoding({0, 0}, 9);
        pipelinesBeforeFailure = 1; refused = false;
        try { pass.prepareColorFormat(VK_FORMAT_R8G8B8A8_UNORM); }
        catch (const std::runtime_error&) { refused = true; }
        pipelinesBeforeFailure = -1;
        checkArtifacts(pass, initialPaths, 3);
        check(refused && pipelines == 3 &&
              pass.recordedOutputEncoding({0, 0}, 9).finalPostShaders.vertex.sha256[0] ==
                  original.finalPostShaders.vertex.sha256[0],
              "second pipeline format failure published or leaked a candidate");
        pass.prepareColorFormat(VK_FORMAT_R8G8B8A8_UNORM);
        checkArtifacts(pass, initialPaths, 3);
        check(pipelines == 5 && !pass.recordedOutputEncoding({0, 0}, 9).shaderSrgbEncode,
              "format candidate published before commit");
        pass.discardPreparedColorFormat();
        checkArtifacts(pass, initialPaths, 3);
        check(pipelines == 3, "discard retained composed format candidates");
        pass.prepareColorFormat(VK_FORMAT_R8G8B8A8_UNORM); pass.commitPreparedColorFormat();
        checkArtifacts(pass, initialPaths, 3);
        auto committed = pass.recordedOutputEncoding({0, 0}, 9);
        check(pipelines == 3 && committed.shaderSrgbEncode && !committed.attachmentSrgbEncode &&
              committed.finalSpecialization.postStage == 2 &&
              committed.finalPostShaders.vertex.sha256[0] != original.finalPostShaders.vertex.sha256[0] &&
              committed.compositionShaders.vertex.sha256[0] == original.compositionShaders.vertex.sha256[0],
              "format commit failed to replace only the native output stages");
        settings.fxaaStrength = 0.0f;
        pass.beginFrame(0); pass.prepareView({0, 0}, left, push, settings);
        committed = pass.recordedOutputEncoding({0, 0}, 9);
        check(!committed.composedImageAa && committed.finalSpecialization.postStage == 0 &&
              committed.shaderSrgbEncode, "direct output did not commit with resolve pipeline");

        // Observe native frees and image destruction, including an AA slot that
        // has since switched off. No descriptor may still refer to a dead image.
        freedSets.clear(); destroyedImageViews.clear();
        const auto lifetimeViolations = destroyedReferencedImages;
        pass.cleanup();
        for (auto set : {leftSet, rightSet, frameOneSet})
            check(std::find(freedSets.begin(), freedSets.end(), set) != freedSets.end(),
                  "cleanup retained a composed resolve set");
        for (auto view : {resizedView, rightView, frameOneView})
            check(std::find(destroyedImageViews.begin(), destroyedImageViews.end(), view) != destroyedImageViews.end(),
                  "cleanup retained a composed image");
        check(destroyedReferencedImages == lifetimeViolations && liveSets == 0 && liveImages == 0,
              "cleanup destroyed an image while its descriptor was live");
        const auto freesAfterCleanup = freedSets.size();
        const auto imagesAfterCleanup = destroyedImageViews.size();
        pass.cleanup();
        check(freedSets.size() == freesAfterCleanup && destroyedImageViews.size() == imagesAfterCleanup,
              "repeated cleanup freed composed resources twice");
        pass.prepare();
        pass.initDescriptors({&buffer, &buffer, &buffer, &buffer}, {&buffer, &buffer});
        settings.fxaaStrength = 0.8f;
        detailedWrites.clear();
        pass.beginFrame(0); pass.prepareView({0, 0}, left, push, settings);
        check(pass.composedTarget({0, 0}) && pass.composedTarget({0, 0})->view() != resizedView &&
              detailedWrites.size() == 2 && detailedWrites[0].set != leftSet &&
              detailedWrites[0].view == pass.composedTarget({0, 0})->view(),
              "reprepare did not allocate a fresh composed pair");
    }
    check(liveSets == 0 && liveImages == 0 && pipelines == 0 && destroyedReferencedImages == 0,
          "composed owner cleanup leaked per-view resources");
    {
        auto composedQuality = quality; composedQuality.composedImageFXAA = true;
        supportComposedFormat = false;
        PostProcessPass pass(&context, &descriptors, 1, VK_FORMAT_R8G8B8A8_SRGB, composedQuality);
        bool refused = false;
        try { pass.prepare(); } catch (const std::runtime_error&) { refused = true; }
        supportComposedFormat = true;
        checkArtifacts(pass, createdShaderPaths.size(), 0);
        check(refused && layouts == 0 && pipelineLayouts == 0 && pipelines == 0 &&
              liveImages == 0 && liveSets == 0,
              "unsupported composed format was accepted or leaked partial ownership");
    }
    for (bool failLayout : {true, false}) {
        destroyed.clear(); failPipelineLayout = failLayout; failPipeline = !failLayout;
        PostProcessPass pass(&context, &descriptors, 1, VK_FORMAT_R8G8B8A8_SRGB, quality);
        bool rejected = false;
        try { pass.prepare(); } catch (const std::runtime_error&) { rejected = true; }
        check(rejected && pipelines == 0 && pipelineLayouts == 0 && layouts == 0,
              "failed layout/pipeline construction leaked native owners");
    }
    failPipelineLayout = failPipeline = false;
    destroyed.clear(); failUpload = true;
    {
        PostProcessPass pass(&context, &descriptors, 1, VK_FORMAT_R8G8B8A8_SRGB, quality);
        bool rejected = false;
        try { pass.prepare(); } catch (const std::runtime_error&) { rejected = true; }
        check(rejected && pipelines == 0 && pipelineLayouts == 0 && layouts == 0,
              "partial post initialization leaked native owners");
    }
    failUpload = false;
}
