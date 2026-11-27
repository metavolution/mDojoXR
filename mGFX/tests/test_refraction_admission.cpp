// Real MeshPass variant selection/playback with device-free pipeline/Vulkan doubles.
#include "MeshPass.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/ShaderVariant.h"
#ifdef MGFX_TEST_POLICY_OWNER_FIXTURE
#include "recording_policy_owner_fixture.h"
#endif

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace {
std::vector<mgfx::vk::Pipeline::CreateInfo> pipelineRecipes;
std::unordered_map<const mgfx::vk::Pipeline*, mgfx::vk::Pipeline::CreateInfo> pipelineByObject;
mgfx::vk::Pipeline::CreateInfo boundRecipe;
mgfx::pbr::MeshPushConstantBlock pushed{};
struct PushWrite {
    VkPipelineLayout layout;
    VkShaderStageFlags stages;
    std::uint32_t offset, size;
};
std::vector<PushWrite> pushWrites;
struct IndirectWrite {
    VkBuffer buffer;
    VkDeviceSize offset;
    std::uint32_t count, stride;
    bool indexed;
};
std::vector<IndirectWrite> indirectWrites;
unsigned pushes = 0;
unsigned indirectDraws = 0;
unsigned clipRecipeAttempts = 0;
unsigned pipelineLayoutCreations = 0;
bool missingRecipeShader = false;
int inspectionDriftCountdown = -1;
int recipeCreationCountdown = -1;
VkResult recipeCreationFailure = VK_SUCCESS;
unsigned fixtureShaderRevision = 0;
bool unsupportedRecipeFormat = false;
#ifdef MGFX_TEST_COLD_SOLID_RECIPES
std::size_t shaderInspections = 0;
std::unordered_map<const mgfx::vk::Pipeline*, bool> terrainSpecializations;
#endif
enum class ClipFailure { None, Ordinary, DeviceLost, SurfaceLost };
ClipFailure clipFailure = ClipFailure::None;

void check(bool okay, const char* message) {
    if (!okay) throw std::runtime_error(message);
}
} // namespace

namespace mgfx::vk {
ShaderModuleContentIdentity inspectShaderFile(const std::string& path, VkShaderStageFlagBits stage) {
#ifdef MGFX_TEST_COLD_SOLID_RECIPES
    ++shaderInspections;
#endif
    if (missingRecipeShader) throw std::runtime_error("fixture missing shader: " + path);
    ShaderModuleContentIdentity result;
    result.byteCount = 4;
    result.sha256[0] = static_cast<std::uint8_t>(stage);
    for (char c : path) result.sha256[1] ^= static_cast<std::uint8_t>(c);
    if (stage == VK_SHADER_STAGE_FRAGMENT_BIT && path.find("shaders/mesh.frag") != std::string::npos)
        result.sha256[2] = static_cast<std::uint8_t>(fixtureShaderRevision);
    if (inspectionDriftCountdown == 0) result.sha256[31] ^= 1U;
    else if (inspectionDriftCountdown > 0) --inspectionDriftCountdown;
    return result;
}
GraphicsShaderContentIdentity Pipeline::inspectLiteralReload(
        const std::string& vertex, const std::string& fragment, std::uint64_t maxBytes) const {
    if (!hasAuthoringBaseline() || maxBytes < 4 || fixtureShaderRevision == 2U)
        throw std::runtime_error("fixture rejected shader structure or missing baseline");
    return {inspectShaderFile(vertex, VK_SHADER_STAGE_VERTEX_BIT),
            inspectShaderFile(fragment, VK_SHADER_STAGE_FRAGMENT_BIT)};
}
VertexInputDescription vertexInputDescription() { return {}; }
VertexInputDescription opaqueUnlitVertexInputDescription() { return {}; }
VertexInputDescription compactVertexInputDescription() { return {}; }
VertexInputDescription waterVertexInputDescription() { return {}; }
Pipeline::Pipeline(Context& ctx, const CreateInfo& info) : m_ctx(&ctx) {
    if (recipeCreationFailure != VK_SUCCESS)
        throw VulkanError("fixture recipe native failure", recipeCreationFailure);
    if (info.authoringBaseline && fixtureShaderRevision == 2U)
        throw std::runtime_error("fixture rejected shader structure");
    if (recipeCreationCountdown == 0) throw std::runtime_error("fixture pipeline failure");
    if (recipeCreationCountdown > 0) --recipeCreationCountdown;
    if (info.vertexShaderPath.find("MGFX_MESH_REFLECTION_CLIP_1") != std::string::npos) {
        ++clipRecipeAttempts;
        if (clipFailure == ClipFailure::Ordinary) throw std::runtime_error("fixture recipe unavailable");
        if (clipFailure == ClipFailure::DeviceLost) throw VulkanError("fixture device loss", VK_ERROR_DEVICE_LOST);
        if (clipFailure == ClipFailure::SurfaceLost) throw VulkanError("fixture surface loss", VK_ERROR_SURFACE_LOST_KHR);
    }
    if (info.retainShaderContentIdentity) {
        m_shaderContentIdentity.vertex = inspectShaderFile(info.vertexShaderPath, VK_SHADER_STAGE_VERTEX_BIT);
        m_shaderContentIdentity.fragment = inspectShaderFile(info.fragmentShaderPath, VK_SHADER_STAGE_FRAGMENT_BIT);
        const auto matches = [](const auto& expected, const auto& actual) {
            return !expected.valid() ||
                (expected.byteCount == actual.byteCount && expected.sha256 == actual.sha256);
        };
        if (!matches(info.expectedShaderContentIdentity.vertex, m_shaderContentIdentity.vertex) ||
            !matches(info.expectedShaderContentIdentity.fragment, m_shaderContentIdentity.fragment))
            throw std::runtime_error("fixture shader changed after inspection");
    }
    pipelineRecipes.push_back(info);
    pipelineByObject.emplace(this, info);
#ifdef MGFX_TEST_COLD_SOLID_RECIPES
    bool terrain = false;
    if (const auto* spec = info.fragmentSpecializationInfo) {
        for (std::uint32_t i = 0; i < spec->mapEntryCount; ++i) {
            const auto& entry = spec->pMapEntries[i];
            if (entry.constantID == 2) {
                check(entry.size == sizeof(VkBool32) && entry.offset + entry.size <= spec->dataSize,
                      "invalid terrain specialization");
                VkBool32 value = VK_FALSE;
                std::memcpy(&value, static_cast<const std::byte*>(spec->pData) + entry.offset, sizeof(value));
                terrain = value != VK_FALSE;
            }
        }
    }
    terrainSpecializations.emplace(this, terrain);
#endif
    if (info.retainShaderWords) {
        m_vertexShaderWords = {1U};
        m_fragmentShaderWords = {fixtureShaderRevision + 1U};
    }
}
Pipeline::~Pipeline() {
#ifdef MGFX_TEST_COLD_SOLID_RECIPES
    terrainSpecializations.erase(this);
#endif
    pipelineByObject.erase(this);
}
void Pipeline::bind(VkCommandBuffer) const noexcept {
    boundRecipe = pipelineByObject.at(this);
}
void Pipeline::bindAndSetViewport(VkCommandBuffer, VkExtent2D, VkOffset2D) const {
    boundRecipe = pipelineByObject.at(this);
}
VkPipelineLayout createPipelineLayout(VkDevice, std::span<const VkDescriptorSetLayout>,
                                      std::uint32_t, VkShaderStageFlags) {
    ++pipelineLayoutCreations;
    return reinterpret_cast<VkPipelineLayout>(1);
}
Buffer::~Buffer() = default;
Buffer::Buffer(Context& context, VkDeviceSize size, VkBufferUsageFlags, BufferLocation location, bool)
    : m_ctx(&context), m_buffer(reinterpret_cast<VkBuffer>(size)), m_size(size), m_location(location) {}
Mesh::Mesh(Context&, Buffer* vbo, Buffer* ibo, std::size_t vertices, std::size_t indices,
           std::vector<MeshChunk>)
    : m_vboRef(vbo), m_iboRef(ibo), m_vertexCount(vertices), m_indexCount(indices) {}
Image::~Image() = default;
#ifdef MGFX_TEST_POLICY_OWNER_FIXTURE
DescriptorAllocator::DescriptorAllocator(Context& context, std::uint32_t,
        const std::vector<VkDescriptorPoolSize>&) : m_ctx(&context) {}
DescriptorAllocator::~DescriptorAllocator() = default;
void DescriptorAllocator::free(VkDescriptorSet) noexcept {}
#endif
} // namespace mgfx::vk

namespace mgfx {
MaterialLibrary::MaterialLibrary(vk::Context* ctx, vk::DescriptorAllocator*, const MaterialLibraryConfig& cfg)
    : m_ctx(ctx), m_cfg(cfg) { m_materials.emplace_back(); }
MaterialLibrary::~MaterialLibrary() = default;
const MaterialEntry& MaterialLibrary::get(MaterialHandle handle) { return m_materials.at(handle); }
const MaterialEntry& MaterialLibrary::getForDraw(MaterialHandle handle) { return m_materials.at(handle); }
} // namespace mgfx

extern "C" {
VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineLayout(VkDevice, VkPipelineLayout, const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat,
    VkFormatProperties* properties) {
    *properties = {};
    if (!unsupportedRecipeFormat) properties->optimalTilingFeatures =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
}
VKAPI_ATTR void VKAPI_CALL vkCmdPushConstants(VkCommandBuffer, VkPipelineLayout layout,
    VkShaderStageFlags stages, std::uint32_t offset, std::uint32_t size, const void* bytes) {
    check(bytes && size > 0 && offset <= sizeof(pushed) && size <= sizeof(pushed) - offset &&
          (offset % 4U) == 0 && (size % 4U) == 0, "invalid push constant range");
    check(stages == (VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT),
          "mesh push stages changed");
    std::memcpy(reinterpret_cast<std::uint8_t*>(&pushed) + offset, bytes, size);
    pushWrites.push_back({layout, stages, offset, size});
    ++pushes;
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint,
    VkPipelineLayout, std::uint32_t, std::uint32_t, const VkDescriptorSet*, std::uint32_t, const std::uint32_t*) {}
VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers(VkCommandBuffer, std::uint32_t,
    std::uint32_t, const VkBuffer*, const VkDeviceSize*) {}
VKAPI_ATTR void VKAPI_CALL vkCmdBindIndexBuffer(VkCommandBuffer, VkBuffer, VkDeviceSize, VkIndexType) {}
VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndirect(VkCommandBuffer, VkBuffer buffer, VkDeviceSize offset,
    std::uint32_t count, std::uint32_t stride) {
    indirectWrites.push_back({buffer, offset, count, stride, false});
    ++indirectDraws;
}
VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndexedIndirect(VkCommandBuffer, VkBuffer buffer, VkDeviceSize offset,
    std::uint32_t count, std::uint32_t stride) {
    indirectWrites.push_back({buffer, offset, count, stride, true});
}
VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndexed(VkCommandBuffer, std::uint32_t, std::uint32_t,
    std::uint32_t, std::int32_t, std::uint32_t) {}
}

int main() try {
    using namespace mgfx;
    vk::Context context;
    MaterialLibrary materials(&context, nullptr, {});
#if defined(MGFX_TEST_COLD_SOLID_RECIPES)
    using Surface = MeshPass::MeshSurfacePass;
    using Request = MeshPass::RecipeRequest;
    using Readiness = MeshPass::RecipeReadiness;
    using Strategy = OpaqueSolidPreparationStrategy;
    const auto config = [] {
        MeshPassConfig cfg{};
        cfg.hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        cfg.depthFormat = VK_FORMAT_D32_SFLOAT;
        cfg.viewSetLayout = reinterpret_cast<VkDescriptorSetLayout>(1);
        cfg.materialSetLayout = reinterpret_cast<VkDescriptorSetLayout>(2);
        cfg.opaqueSolidRecipeSelection = OpaqueSolidRecipeSelection{1, 4};
        cfg.terrainLayersEnabled = true;
        cfg.allowColdSolidPreparation = true;
        return cfg;
    };
    const std::array<Request, 4> requests{{
        {.surface = Surface::Opaque},
        {.surface = Surface::Opaque, .doubleSided = true},
        {.surface = Surface::Opaque, .doubleSided = true},
        {.surface = Surface::Opaque, .doubleSided = true, .compact = true},
    }};
    std::vector<std::string> comparison[2];
    std::vector<std::string> artifactPaths[2];
    std::size_t reads[2]{};
    unsigned strategyIndex = 0;
    for (const auto strategy : {Strategy::ExperimentalRequests, Strategy::CompiledDemand}) {
        MeshPass pass(&context, config());
        FrameRenderPlan frame{};
        const auto* old = pass.meshPipelineFor(Surface::Opaque, false, frame);
        const auto before = pass.shaderArtifacts();
        check(old && pass.opaqueSolidRecipeLanes() == 1, "initial solid lane is missing");

        const std::span<const Request> empty;
        auto noop = pass.prepareOpaqueSolidRecipes(empty, 0, strategy);
        check(noop.preparation.readiness == Readiness::Ready && noop.preparation.newPipelines == 0 &&
              pass.canCommitOpaqueSolidRecipes(noop), "empty demand was not a committable no-op");
        pass.commitOpaqueSolidRecipes(std::move(noop));

        const auto nativeBefore = pipelineRecipes.size();
        auto pending = pass.prepareOpaqueSolidRecipes(requests, 7, strategy);
        check(pending.preparation.readiness == Readiness::Pending && pending.preparation.newPipelines == 0 &&
              pipelineRecipes.size() == nativeBefore && !pass.canCommitOpaqueSolidRecipes(pending),
              "insufficient cold budget created or published native pipelines");

        shaderInspections = 0;
        auto candidate = pass.prepareOpaqueSolidRecipes(requests, 8, strategy);
        reads[strategyIndex] = shaderInspections;
        check(candidate.preparation.readiness == Readiness::Ready && candidate.preparation.newPipelines == 8 &&
              candidate.preparation.recipes.size() == 12 && pass.canCommitOpaqueSolidRecipes(candidate),
              "deduplicated request did not prepare all selected solid slots");
        check(pass.opaqueSolidRecipeLanes() == 1 && pass.shaderArtifacts().paths == before.paths &&
              pass.meshPipelineFor(Surface::Opaque, false, frame) == old &&
              !pass.meshPipelineFor(Surface::Opaque, true, frame),
              "uncommitted demand changed active lanes or artifacts");
        for (const auto& evidence : candidate.preparation.recipes)
            check(evidence.loadedIdentityVerified && evidence.shaders.valid(), "candidate lacks loaded shader identity");
        pass.commitOpaqueSolidRecipes(std::move(candidate));
        check(pass.opaqueSolidRecipeLanes() == 11 && pass.meshPipelineFor(Surface::Opaque, false, frame) == old,
              "commit lost an existing solid lane or failed to admit requested lanes");
        const auto after = pass.shaderArtifacts();
        check(after.pipelineCount == before.pipelineCount + 8,
              "committed artifact slot count is wrong");
        artifactPaths[strategyIndex] = after.paths;
        for (bool normals : {false, true}) for (bool compact : {false, true}) {
            frame.writeNormalGBuffer = normals;
            for (auto material : {MaterialExecutionClass::CorePbr, MaterialExecutionClass::ExtendedPbr}) {
                const auto* pipeline = pass.meshPipelineFor(Surface::Opaque, true, frame, compact, material);
                check(pipeline && pipelineByObject.contains(pipeline), "committed native slot is missing");
                const auto& info = pipelineByObject.at(pipeline);
                const bool core = material == MaterialExecutionClass::CorePbr;
                const bool terrain = terrainSpecializations.at(pipeline);
                check(info.colorFormat == config().hdrFormat && info.depthFormat == config().depthFormat &&
                      info.rasterizationSamples == VK_SAMPLE_COUNT_1_BIT && info.depthTest && info.depthWrite &&
                      !info.alphaBlend && info.cullMode == VK_CULL_MODE_NONE &&
                      info.setLayouts == std::vector<VkDescriptorSetLayout>{config().viewSetLayout, config().materialSetLayout} &&
                      info.sharedLayout == pass.pipelineLayout() && terrain == (!core && !compact) &&
                      (info.fragmentShaderPath.find("MGFX_MESH_CORE_MATERIAL_1") != std::string::npos) == core &&
                      info.additionalColorFormats.size() == (normals ? 1U : 0U),
                      "cold pipeline differs from the expected raster and terrain contract");
                comparison[strategyIndex].push_back(info.vertexShaderPath + "|" + info.fragmentShaderPath +
                    "|" + std::to_string(normals) + "|" + std::to_string(terrain));
            }
        }
        std::sort(comparison[strategyIndex].begin(), comparison[strategyIndex].end());

        const auto created = pipelineRecipes.size();
        auto repeated = pass.prepareOpaqueSolidRecipes(requests, 0, strategy);
        check(repeated.preparation.readiness == Readiness::Ready && repeated.preparation.newPipelines == 0 &&
              pass.canCommitOpaqueSolidRecipes(repeated) && pipelineRecipes.size() == created,
              "already admitted requests were not a zero-budget no-op");

        const std::array<Request, 1> omitted{{{.surface = Surface::Opaque, .compact = true}}};
        const auto* retained = pass.meshPipelineFor(Surface::Opaque, false, frame);
        const auto manifest = pass.shaderArtifacts();
        const auto live = pipelineByObject.size();
        for (int failure = 0; failure < 3; ++failure) {
            missingRecipeShader = failure == 0;
            inspectionDriftCountdown = failure == 1 ? 1 : -1;
            recipeCreationCountdown = failure == 2 ? 1 : -1;
            auto failed = pass.prepareOpaqueSolidRecipes(omitted, 4, strategy);
            missingRecipeShader = false;
            inspectionDriftCountdown = recipeCreationCountdown = -1;
            check(failed.preparation.readiness == Readiness::Refused && failed.preparation.newPipelines == 0 &&
                  !pass.canCommitOpaqueSolidRecipes(failed) && pass.opaqueSolidRecipeLanes() == 11 &&
                  pass.meshPipelineFor(Surface::Opaque, false, frame) == retained &&
                  pass.shaderArtifacts().paths == manifest.paths && pipelineByObject.size() == live,
                  "failed cold candidate changed the active owner");
        }
        check(pass.preparePipelineFormats(config().hdrFormat, VK_FORMAT_D24_UNORM_S8_UINT),
              "format candidate was not prepared");
        check(!pass.canCommitOpaqueSolidRecipes(repeated), "pending format did not block an existing cold plan");
        auto duringFormat = pass.prepareOpaqueSolidRecipes(omitted, 4, strategy);
        check(duringFormat.preparation.readiness == Readiness::Refused && duringFormat.preparation.newPipelines == 0 &&
              !pass.canCommitOpaqueSolidRecipes(duringFormat), "cold preparation accepted a pending format");
        pass.discardPreparedPipelineFormats();

        auto stale = pass.prepareOpaqueSolidRecipes(omitted, 4, strategy);
        check(pass.canCommitOpaqueSolidRecipes(stale), "stale fixture plan was not initially ready");
        {
            MeshPass foreign(&context, config());
            check(!foreign.canCommitOpaqueSolidRecipes(stale), "foreign owner accepted a candidate");
        }
        auto winner = pass.prepareOpaqueSolidRecipes(omitted, 4, strategy);
        check(pass.canCommitOpaqueSolidRecipes(winner), "winner candidate was not ready");
        pass.commitOpaqueSolidRecipes(std::move(winner));
        check(pass.opaqueSolidRecipeLanes() == 15 && !pass.canCommitOpaqueSolidRecipes(stale) &&
              pass.meshPipelineFor(Surface::Opaque, false, frame) == retained,
              "stale plan remained committable or displaced an unrelated slot");
        ++strategyIndex;
    }
    {
        auto cfg = config();
        cfg.allowLiteralReload = true;
        MeshPass authoring(&context, cfg);
        auto unsupported = authoring.prepareOpaqueSolidRecipes(requests, 8, Strategy::CompiledDemand);
        check(unsupported.preparation.readiness == Readiness::Refused && unsupported.preparation.newPipelines == 0 &&
              !authoring.canCommitOpaqueSolidRecipes(unsupported),
              "cold preparation accepted a literal-authoring owner");
    }
    check(comparison[0] == comparison[1] && artifactPaths[0] == artifactPaths[1] && reads[1] < reads[0],
          "A/B cold recipes differ or compiled demand did not reduce fixture preflight reads");
    std::puts("Cold solid recipes: candidate and publication checks passed");
#elif defined(MGFX_TEST_MESH_SHADER_ARTIFACTS)
    using Surface = MeshPass::MeshSurfacePass;
    using Readiness = MeshPass::RecipeReadiness;
    using PipelineSet = std::unordered_set<const vk::Pipeline*>;
    const auto livePipelines = [] {
        PipelineSet result;
        for (const auto& [pipeline, info] : pipelineByObject) result.insert(pipeline);
        return result;
    };
    const auto verify = [](const auto& artifacts, const PipelineSet& pipelines) {
        std::vector<std::string> paths;
        for (const auto* pipeline : pipelines) {
            const auto& info = pipelineByObject.at(pipeline);
            paths.push_back(info.vertexShaderPath);
            paths.push_back(info.fragmentShaderPath);
        }
        std::sort(paths.begin(), paths.end());
        paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
        check(artifacts.pipelineCount == pipelines.size() && artifacts.paths == paths,
              "manifest differs from live pipeline CreateInfo");
    };
    const auto same = [](const auto& a, const auto& b) {
        return a.pipelineCount == b.pipelineCount && a.paths == b.paths;
    };
    const auto contains = [](const auto& artifacts, const char* part) {
        return std::any_of(artifacts.paths.begin(), artifacts.paths.end(),
            [part](const auto& path) { return path.find(part) != std::string::npos; });
    };
    const auto config = [] {
        MeshPassConfig cfg{};
        cfg.hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        cfg.depthFormat = VK_FORMAT_D32_SFLOAT;
        cfg.viewSetLayout = reinterpret_cast<VkDescriptorSetLayout>(1);
        cfg.materialSetLayout = reinterpret_cast<VkDescriptorSetLayout>(2);
        cfg.writeNormalGBufferConstraint = false;
        cfg.opaqueSolidRecipeSelection = OpaqueSolidRecipeSelection{1, 2};
        cfg.opaqueAlphaMaskRecipeSelection = OpaqueAlphaMaskRecipeSelection{1, 2};
        return cfg;
    };
    {
        auto cfg = config();
        cfg.digitalPanelSetLayout = reinterpret_cast<VkDescriptorSetLayout>(3);
        cfg.waterVerticesEnabled = true;
        cfg.allowLiteralReload = true;
        MeshPass pass(&context, cfg);
        auto active = livePipelines();
        const auto initial = pass.shaderArtifacts();
        verify(initial, active);
        check(contains(initial, "mesh_digital_panel.frag") && contains(initial, "MGFX_WATER_COMPACT_1"),
              "HDR manifest omitted digital or water shader");
#if MGFX_ENABLE_IMPLICIT_GBUFFER
        check(contains(initial, "implicit_gbuffer.frag"), "implicit manifest shader missing");
#endif
        FrameRenderPlan plan{};
        PipelineSet ordinaryPipelines;
        for (auto material : {MaterialExecutionClass::CorePbr, MaterialExecutionClass::ExtendedPbr})
            for (auto surface : {Surface::Opaque, Surface::OpaqueAlphaMask}) {
                const auto* pipeline = pass.meshPipelineFor(surface, false, plan, false, material);
                check(pipeline != nullptr, "selected ordinary pipeline missing");
                ordinaryPipelines.insert(pipeline);
            }
        const auto ordinary = pass.ordinaryOpaqueShaderArtifacts();
        verify(ordinary, ordinaryPipelines);
        check(ordinary.pipelineCount < initial.pipelineCount, "ordinary manifest is no longer a subset");

        check(pass.preparePipelineFormats(cfg.hdrFormat, VK_FORMAT_D24_UNORM_S8_UINT),
              "format candidate missing");
        verify(pass.shaderArtifacts(), active);
        check(same(pass.shaderArtifacts(), initial) && same(pass.ordinaryOpaqueShaderArtifacts(), ordinary),
              "format candidate changed active manifests");
        pass.discardPreparedPipelineFormats();
        verify(pass.shaderArtifacts(), livePipelines());
        recipeCreationCountdown = 1;
        bool failed = false;
        try { (void)pass.preparePipelineFormats(cfg.hdrFormat, VK_FORMAT_D24_UNORM_S8_UINT); }
        catch (const std::runtime_error&) { failed = true; }
        recipeCreationCountdown = -1;
        check(failed && same(pass.shaderArtifacts(), initial) &&
              same(pass.ordinaryOpaqueShaderArtifacts(), ordinary), "failed candidate changed manifests");
        verify(pass.shaderArtifacts(), livePipelines());
        check(pass.preparePipelineFormats(cfg.hdrFormat, VK_FORMAT_D24_UNORM_S8_UINT),
              "second format candidate missing");
        pass.commitPreparedPipelineFormats();
        check(pass.depthFormat() == VK_FORMAT_D24_UNORM_S8_UINT &&
              same(pass.shaderArtifacts(), initial) && same(pass.ordinaryOpaqueShaderArtifacts(), ordinary),
              "format commit changed shader manifest");
        verify(pass.shaderArtifacts(), livePipelines());
        fixtureShaderRevision = 1;
        const auto reload = pass.inspectLiteralReload();
        check(reload.preparation.readiness == Readiness::Ready && reload.preparation.contentChanged,
              "changed literal reload unavailable");
        active = livePipelines();
        auto candidate = pass.buildLiteralReload(reload);
        check(candidate && candidate->shaderArtifacts().pipelineCount == 0 && candidate->shaderArtifacts().paths.empty(),
              "private delta candidate reports a generation manifest");
        verify(pass.shaderArtifacts(), active);
        pass.swapLiteralReloadPipelines(*candidate);
        check(same(pass.shaderArtifacts(), initial) && same(pass.ordinaryOpaqueShaderArtifacts(), ordinary) &&
              candidate->shaderArtifacts().pipelineCount == 0 && candidate->shaderArtifacts().paths.empty(),
              "literal swap changed manifests");
        candidate.reset();
        verify(pass.shaderArtifacts(), livePipelines());
        fixtureShaderRevision = 0;
    }
    {
        auto cfg = config();
        cfg.hdrFormat = VK_FORMAT_R8G8B8A8_SRGB;
        cfg.directOutput = true;
        cfg.inlineUnlitMaterials = true;
        cfg.texturedUnlitMaterials = true;
        cfg.analyticUnlitGuides = true;
        MeshPass pass(&context, cfg);
        const auto artifacts = pass.shaderArtifacts();
        verify(artifacts, livePipelines());
        check(contains(artifacts, "mesh_opaque_unlit_inline.frag") &&
              contains(artifacts, "mesh_opaque_unlit_textured.frag") &&
              contains(artifacts, "mesh_opaque_unlit_guide.frag") &&
              contains(artifacts, "mesh_translucent_unlit_inline.frag"),
              "direct unlit family missing from manifest");
        check(pass.ordinaryOpaqueShaderArtifacts().pipelineCount < artifacts.pipelineCount,
              "direct ordinary manifest includes other families");
    }
    for (auto failure : {ClipFailure::None, ClipFailure::Ordinary}) {
        auto cfg = config();
        cfg.translucentEnabled = false;
        cfg.planarReflectionOnly = true;
        cfg.opaqueSolidRecipeSelection.reset();
        cfg.opaqueAlphaMaskRecipeSelection.reset();
        cfg.reflectionVertexClipEnabled = true;
        clipFailure = failure;
        MeshPass pass(&context, cfg);
        clipFailure = ClipFailure::None;
        const auto artifacts = pass.shaderArtifacts();
        verify(artifacts, livePipelines());
        check(contains(artifacts, "MGFX_MESH_REFLECTION_FRAGMENT_CLIP_1") &&
              contains(artifacts, "MGFX_MESH_REFLECTION_CLIP_1") == (failure == ClipFailure::None),
              "reflection manifest includes failed clip paths or misses successful paths");
        check(pass.ordinaryOpaqueShaderArtifacts().pipelineCount == 0 &&
              pass.ordinaryOpaqueShaderArtifacts().paths.empty(), "reflection ordinary manifest changed");
    }
    std::puts("Mesh shader artifacts: live families and transactional manifests passed");
#elif defined(MGFX_TEST_SELECTED_MASK_RECIPES)
    using Surface = MeshPass::MeshSurfacePass;
    using Request = MeshPass::RecipeRequest;
    using Readiness = MeshPass::RecipeReadiness;
    using Status = MeshRecipeStatus;
    const auto assess = [](std::uint32_t lanes, std::uint32_t budget, bool compact,
                           bool masks, std::uint32_t layouts = 1) {
        return assessOpaqueAlphaMaskRecipes({lanes, budget}, compact, masks, layouts);
    };
    check(assess(0, 0, false, false).status == Status::Ready, "empty selection was refused");
    check(assess(9, 4, true, true).status == Status::Ready &&
          assess(9, 4, true, true).requiredPipelines == 4, "single-layout assessment is wrong");
    check(assess(9, 7, true, true, 2).status == Status::Pending &&
          assess(9, 7, true, true, 2).requiredPipelines == 8, "two-layout budget is wrong");
    check(assess(9, 8, true, true, 2).status == Status::Ready, "exact budget was refused");
    for (const auto result : {assess(16, 99, true, true), assess(4, 99, false, true),
                              assess(1, 99, true, false), assess(0, 99, true, true, 0),
                              assess(0, 99, true, true, 3)})
        check(result.status == Status::Refused, "invalid selection was admitted");

    const auto config = [] {
        MeshPassConfig cfg{};
        cfg.hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        cfg.depthFormat = VK_FORMAT_D32_SFLOAT;
        cfg.viewSetLayout = reinterpret_cast<VkDescriptorSetLayout>(1);
        cfg.materialSetLayout = reinterpret_cast<VkDescriptorSetLayout>(2);
        cfg.translucentEnabled = true;
        cfg.compactInstancePipelines = true;
        cfg.opaqueAlphaMaskPipelines = true;
        return cfg;
    };
    const auto checkLanes = [&](MeshPass& pass, std::uint32_t lanes, bool twoLayouts) {
        for (bool normals : {false, true}) {
            if (normals && !twoLayouts) continue;
            FrameRenderPlan plan{};
            plan.writeNormalGBuffer = normals;
            for (auto material : {MaterialExecutionClass::CorePbr, MaterialExecutionClass::ExtendedPbr}) {
                for (bool compact : {false, true}) for (bool sided : {false, true}) {
                    const auto* mask = pass.meshPipelineFor(Surface::OpaqueAlphaMask, sided, plan, compact, material);
                    const auto lane = (compact ? 2U : 0U) | (sided ? 1U : 0U);
                    check(bool(mask) == bool(lanes & (1U << lane)), "selected mask lane differs from manifest");
                    check(pass.meshPipelineFor(Surface::Opaque, sided, plan, compact, material),
                          "selection suppressed an eager solid lane");
                    if (mask) check(pipelineByObject.contains(mask), "selected mask pipeline is not live");
                }
            }
            for (bool sided : {false, true})
                check(pass.meshPipelineFor(Surface::TranslucentAlphaMask, sided, plan),
                      "selection suppressed translucent mask");
        }
    };
    {
        auto cfg = config();
        cfg.writeNormalGBufferConstraint = false;
        MeshPass eager(&context, cfg);
        check(eager.selectedOpaqueAlphaMaskPipelineCount() == 0, "eager mode reported selected work");
        checkLanes(eager, 15, false);
        const auto before = pipelineRecipes.size();
        const std::vector<Request> repeated(MeshPass::kMaxPreparedRecipes + 1,
                                             Request{.surface = Surface::Opaque});
        const auto prepared = eager.prepareRecipes(repeated, 0);
        check(prepared.readiness == Readiness::Ready && prepared.newPipelines == 0 &&
              prepared.recipes.size() == repeated.size() && pipelineRecipes.size() == before,
              "eager preparation rejected valid repeated requests");
    }
    for (int invalid = 0; invalid != 5; ++invalid) {
        auto cfg = config();
        cfg.writeNormalGBufferConstraint = false;
        cfg.opaqueAlphaMaskRecipeSelection = OpaqueAlphaMaskRecipeSelection{1, 2};
        if (invalid == 0) cfg.opaqueAlphaMaskRecipeSelection = OpaqueAlphaMaskRecipeSelection{16, 99};
        if (invalid == 1) cfg.opaqueAlphaMaskRecipeSelection = OpaqueAlphaMaskRecipeSelection{1, 1};
        if (invalid == 2) { cfg.compactInstancePipelines = false; cfg.opaqueAlphaMaskRecipeSelection->lanes = 4; }
        if (invalid == 3) cfg.opaqueAlphaMaskPipelines = false;
        if (invalid == 4) cfg.planarReflectionOnly = true;
        const auto before = pipelineRecipes.size();
        bool rejected = false;
        try { MeshPass pass(&context, cfg); } catch (const std::exception&) { rejected = true; }
        check(rejected && pipelineRecipes.size() == before, "invalid constructor created native pipelines");
    }
    {
        auto cfg = config();
        cfg.opaqueAlphaMaskRecipeSelection = OpaqueAlphaMaskRecipeSelection{9, 8};
        const auto live = pipelineByObject.size();
        inspectionDriftCountdown = 1;
        bool rejected = false;
        try { MeshPass pass(&context, cfg); } catch (const std::exception&) { rejected = true; }
        inspectionDriftCountdown = -1;
        check(rejected && pipelineByObject.size() == live,
              "selected shader drift did not roll back constructor pipelines");
    }
    {
        FrameDrawIndex index(4, 4, false, false, false, false, true, true, 1U);
        std::vector<Drawable::Item> items(1);
        items[0].alphaTestedShadow = true;
        items[0].viewMask = kDrawViewMain;
        index.rebuild(items, 4);
        check(index.hasOpaque(), "selected mask draw was not classified");
        items[0].doubleSided = true;
        bool rejected = false;
        try { index.rebuild(items, 4); } catch (const std::invalid_argument&) { rejected = true; }
        check(rejected && !index.hasOpaque(), "omitted main mask lane was classified");
        items[0].viewMask = kDrawViewShadow | kDrawViewReflection;
        index.rebuild(items, 4);
        check(index.hasShadowCasters() && !index.hasOpaque(), "non-main mask was incorrectly refused");
        items[0].viewMask = kDrawViewMain;
        items[0].translucent = true;
        index.rebuild(items, 4);
        check(index.hasTranslucent(), "translucent mask was incorrectly refused");
    }
    for (bool authoring : {false, true}) {
        auto cfg = config();
        cfg.allowLiteralReload = authoring;
        cfg.opaqueAlphaMaskRecipeSelection = OpaqueAlphaMaskRecipeSelection{9, 8};
        MeshPass pass(&context, cfg);
        check(pass.selectedOpaqueAlphaMaskPipelineCount() == 8, "selected pipeline count is wrong");
        checkLanes(pass, 9, true);
        const auto beforePrepare = pipelineRecipes.size();
        const std::array<Request, 1> admitted{{{.surface = Surface::OpaqueAlphaMask}}};
        const auto prepared = pass.prepareRecipes(admitted, 0);
        check(prepared.readiness == Readiness::Ready && prepared.newPipelines == 0 &&
              prepared.recipes.size() == 4, "selected request did not return both materials and layouts");
        FrameRenderPlan plan{};
        bool seen[2][2]{};
        for (const auto& evidence : prepared.recipes) {
            const auto material = evidence.coreMaterial ? MaterialExecutionClass::CorePbr : MaterialExecutionClass::ExtendedPbr;
            plan.writeNormalGBuffer = evidence.writeNormalGBuffer;
            check(!seen[evidence.coreMaterial][evidence.writeNormalGBuffer],
                  "selected evidence repeated a material and layout");
            seen[evidence.coreMaterial][evidence.writeNormalGBuffer] = true;
            const auto* pipeline = pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan, false, material);
            const auto& recipe = pipelineByObject.at(pipeline);
            check(evidence.vertexPath == recipe.vertexShaderPath && evidence.fragmentPath == recipe.fragmentShaderPath &&
                  evidence.loadedIdentityVerified && evidence.shaders.valid() &&
                  evidence.shaders.vertex.sha256 == pipeline->shaderContentIdentity().vertex.sha256 &&
                  evidence.shaders.fragment.sha256 == pipeline->shaderContentIdentity().fragment.sha256,
                  "selected evidence does not identify the loaded pipeline");
        }
        check(seen[0][0] && seen[0][1] && seen[1][0] && seen[1][1],
              "selected evidence omitted a material or layout");
        plan.writeNormalGBuffer = false;
        const std::vector<Request> oversized(MeshPass::kMaxPreparedRecipes + 1,
                                             Request{.surface = Surface::OpaqueAlphaMask});
        check(pass.prepareRecipes(oversized, 0).readiness == Readiness::Refused,
              "selected preparation exceeded its request bound");
        const std::array<Request, 1> omitted{{{.surface = Surface::OpaqueAlphaMask, .doubleSided = true}}};
        check(pass.prepareRecipes(omitted, 99).readiness == Readiness::Refused &&
              pipelineRecipes.size() == beforePrepare, "preparation lazily created an omitted lane");

        const auto* old = pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan);
        const auto live = pipelineByObject.size();
        check(pass.preparePipelineFormats(cfg.hdrFormat, VK_FORMAT_D24_UNORM_S8_UINT), "format candidate missing");
        check(pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan) == old, "format candidate published early");
        pass.commitPreparedPipelineFormats();
        check(pass.selectedOpaqueAlphaMaskPipelineCount() == 8 && pipelineByObject.size() == live,
              "format rebuild changed selected count or retained a generation");
        checkLanes(pass, 9, true);
        old = pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan);
        recipeCreationCountdown = 1;
        bool failed = false;
        try { (void)pass.preparePipelineFormats(cfg.hdrFormat, VK_FORMAT_D32_SFLOAT); }
        catch (const std::runtime_error&) { failed = true; }
        recipeCreationCountdown = -1;
        check(failed && pass.depthFormat() == VK_FORMAT_D24_UNORM_S8_UINT &&
              pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan) == old && pipelineByObject.size() == live,
              "failed format candidate changed active selection");
        if (authoring) {
            fixtureShaderRevision = 1;
            const auto changed = pass.inspectLiteralReload();
            check(changed.preparation.readiness == Readiness::Ready && changed.preparation.contentChanged,
                  "changed literal reload was not ready");
            auto candidate = pass.buildLiteralReload(changed);
            check(candidate && pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan) == old,
                  "literal reload published early");
            pass.swapLiteralReloadPipelines(*candidate);
            check(pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan) != old && pipelineByObject.contains(old),
                  "literal reload did not preserve predecessor until retirement");
            candidate.reset();
            check(!pipelineByObject.contains(old) && pipelineByObject.size() == live &&
                  pass.selectedOpaqueAlphaMaskPipelineCount() == 8, "literal reload retirement changed selection");
            checkLanes(pass, 9, true);
            fixtureShaderRevision = 0;
        }
    }
    std::puts("Selected mask recipes: assessment, construction and generations passed");
#elif defined(MGFX_TEST_MESH_INITIALIZE)
    using Surface = MeshPass::MeshSurfacePass;
    using Readiness = MeshPass::RecipeReadiness;
    MeshPassConfig cfg{};
    cfg.hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    cfg.depthFormat = VK_FORMAT_D32_SFLOAT;
    cfg.viewSetLayout = reinterpret_cast<VkDescriptorSetLayout>(1);
    cfg.materialSetLayout = reinterpret_cast<VkDescriptorSetLayout>(2);
    cfg.writeNormalGBufferConstraint = false;
    cfg.allowLiteralReload = true;
    cfg.opaqueSolidRecipeSelection = OpaqueSolidRecipeSelection{1, 2};
    cfg.opaqueAlphaMaskRecipeSelection = OpaqueAlphaMaskRecipeSelection{1, 2};
    MeshPass pass(&context, cfg);
    MeshPass::PipelineConfig requested{};
    requested.hdrFormat = cfg.hdrFormat;
    requested.depthFormat = cfg.depthFormat;
    requested.viewSetLayout = cfg.viewSetLayout;
    requested.materialSetLayout = cfg.materialSetLayout;
    FrameRenderPlan plan{};
    const auto layout = pass.pipelineLayout();
    const auto layouts = pipelineLayoutCreations;
    const auto lane = [&](Surface surface, bool sided) {
        return pass.meshPipelineFor(surface, sided, plan);
    };
    const auto checkSelection = [&] {
        check(pass.selectedOpaqueSolidPipelineCount() == 2 &&
              pass.selectedOpaqueAlphaMaskPipelineCount() == 2 &&
              lane(Surface::Opaque, false) && !lane(Surface::Opaque, true) &&
              lane(Surface::OpaqueAlphaMask, false) && !lane(Surface::OpaqueAlphaMask, true),
              "initialize changed construction-selected slots");
    };
    const auto livePipelines = [] {
        std::unordered_set<const vk::Pipeline*> result;
        for (const auto& [pipeline, info] : pipelineByObject) result.insert(pipeline);
        return result;
    };
    checkSelection();
    check(pass.preparePipelineFormats(cfg.hdrFormat, VK_FORMAT_D24_UNORM_S8_UINT),
          "fixture pending generation missing");
    const auto live = livePipelines();
    const auto* original = lane(Surface::Opaque, false);
    const auto artifacts = pass.ordinaryOpaqueShaderArtifacts();
    fixtureShaderRevision = 1;
    const auto reload = pass.inspectLiteralReload();
    check(reload.preparation.readiness == Readiness::Ready && reload.preparation.contentChanged,
          "fixture literal plan missing");
    const auto unchanged = [&] {
        const auto current = pass.ordinaryOpaqueShaderArtifacts();
        check(pass.pipelineAttachments() == RasterPipelineAttachments{cfg.hdrFormat, cfg.depthFormat,
                  VK_SAMPLE_COUNT_1_BIT, false} && lane(Surface::Opaque, false) == original &&
              pass.pipelineLayout() == layout && pipelineLayoutCreations == layouts &&
              livePipelines() == live && current.pipelineCount == artifacts.pipelineCount &&
              current.paths == artifacts.paths, "initialize changed active or pending state on failure");
        checkSelection();
    };
    const auto beforeNoop = pipelineRecipes.size();
    pass.initialize(requested);
    check(pipelineRecipes.size() == beforeNoop, "identical initialize created pipelines");
    unchanged();
    check(bool(pass.buildLiteralReload(reload)), "no-op invalidated literal plan");
    for (int which = 0; which < 2; ++which) {
        auto wrong = requested;
        if (which == 0) wrong.viewSetLayout = reinterpret_cast<VkDescriptorSetLayout>(3);
        else wrong.materialSetLayout = reinterpret_cast<VkDescriptorSetLayout>(4);
        const auto before = pipelineRecipes.size();
        bool rejected = false;
        try { pass.initialize(wrong); } catch (const std::exception&) { rejected = true; }
        check(rejected && pipelineRecipes.size() == before, "changed borrowed layout was accepted");
        unchanged();
    }
    auto replacement = requested;
    replacement.hdrFormat = VK_FORMAT_R8G8B8A8_UNORM;
    for (int failure = 0; failure < 3; ++failure) {
        fixtureShaderRevision = 0;
        missingRecipeShader = failure == 0;
        recipeCreationCountdown = failure == 1 ? 1 : -1;
        recipeCreationFailure = failure == 2 ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
        bool rejected = false;
        try { pass.initialize(replacement); } catch (const std::exception&) { rejected = true; }
        missingRecipeShader = false;
        recipeCreationCountdown = -1;
        recipeCreationFailure = VK_SUCCESS;
        fixtureShaderRevision = 1;
        check(rejected, "initialize failed to propagate pipeline creation failure");
        unchanged();
        check(bool(pass.buildLiteralReload(reload)), "failed initialize invalidated literal plan");
    }
    pass.commitPreparedPipelineFormats();
    check(pass.depthFormat() == VK_FORMAT_D24_UNORM_S8_UINT &&
          lane(Surface::Opaque, false) != original, "initialize failure lost pending generation");
    checkSelection();
    requested.depthFormat = VK_FORMAT_D24_UNORM_S8_UINT;
    const auto stale = pass.inspectLiteralReload();
    check(stale.preparation.readiness == Readiness::Ready && stale.preparation.contentChanged,
          "fixture stale literal plan missing");
    fixtureShaderRevision = 0;
    check(pass.preparePipelineFormats(cfg.hdrFormat, cfg.depthFormat), "second pending generation missing");
    replacement.depthFormat = requested.depthFormat;
    const auto beforeFormat = pipelineRecipes.size();
    pass.initialize(replacement);
    check(pipelineRecipes.size() > beforeFormat && pass.colorFormat() == replacement.hdrFormat &&
          pass.depthFormat() == replacement.depthFormat, "initialize did not publish requested formats");
    for (auto i = beforeFormat; i < pipelineRecipes.size(); ++i)
        check(pipelineRecipes[i].colorFormat == replacement.hdrFormat &&
              pipelineRecipes[i].depthFormat == replacement.depthFormat,
              "initialize built incorrect pipeline formats");
    bool staleRejected = false;
    try { (void)pass.buildLiteralReload(stale); } catch (const std::logic_error&) { staleRejected = true; }
    check(staleRejected, "successful initialize retained stale literal plan");
    const auto* formatted = lane(Surface::Opaque, false);
    pass.commitPreparedPipelineFormats();
    check(lane(Surface::Opaque, false) == formatted && pass.colorFormat() == replacement.hdrFormat &&
          pass.depthFormat() == replacement.depthFormat, "successful initialize retained old pending generation");
    checkSelection();
    replacement.sampleCount = VK_SAMPLE_COUNT_4_BIT;
    replacement.singleSampleTranslucency = true;
    const auto beforeSamples = pipelineRecipes.size();
    pass.initialize(replacement);
    check(pipelineRecipes.size() > beforeSamples && lane(Surface::Opaque, false) != formatted &&
          pass.pipelineAttachments().samples == VK_SAMPLE_COUNT_4_BIT &&
          pass.translucentPipelineAttachments().samples == VK_SAMPLE_COUNT_1_BIT,
          "same-format sample update did not rebuild");
    for (auto i = beforeSamples; i < pipelineRecipes.size(); ++i)
        check(pipelineRecipes[i].rasterizationSamples ==
              (pipelineRecipes[i].alphaBlend ? VK_SAMPLE_COUNT_1_BIT : VK_SAMPLE_COUNT_4_BIT),
              "rebuilt pipeline has wrong sample count");
    checkSelection();
    replacement.translucentEnabled = false;
    const auto beforeTranslucency = pipelineRecipes.size();
    pass.initialize(replacement);
    check(pipelineRecipes.size() > beforeTranslucency && !lane(Surface::Translucent, false) &&
          !lane(Surface::TranslucentAlphaMask, false), "same-format translucency update did not rebuild");
    checkSelection();
    check(pass.pipelineLayout() == layout && pipelineLayoutCreations == layouts,
          "initialize recreated borrowed pipeline layout");
    fixtureShaderRevision = 0;
    std::puts("Mesh initialize: publication, rollback and selected slots passed");
#elif defined(MGFX_TEST_PIPELINE_OPTOUT)
    using Surface = MeshPass::MeshSurfacePass;
    using Request = MeshPass::RecipeRequest;
    using Readiness = MeshPass::RecipeReadiness;
    FrameRenderPlan plan{};
    const auto config = [](bool compact, bool masked) {
        MeshPassConfig cfg{};
        cfg.hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        cfg.depthFormat = VK_FORMAT_D32_SFLOAT;
        cfg.viewSetLayout = reinterpret_cast<VkDescriptorSetLayout>(1);
        cfg.materialSetLayout = reinterpret_cast<VkDescriptorSetLayout>(2);
        cfg.translucentEnabled = true;
        cfg.writeNormalGBufferConstraint = false;
        cfg.allowLiteralReload = true;
        cfg.compactInstancePipelines = compact;
        cfg.opaqueAlphaMaskPipelines = masked;
        return cfg;
    };
    const auto checkCreated = [](std::size_t first, bool compact, bool masked, VkFormat depth) {
        unsigned fullSolid = 0, compactSolid = 0, fullMask = 0, compactMask = 0, translucentMask = 0;
        for (auto i = first; i < pipelineRecipes.size(); ++i) {
            const auto& info = pipelineRecipes[i];
            check(info.depthFormat == depth, "pipeline generation has wrong depth format");
            const bool isCompact = info.vertexShaderPath.find("mesh_compact.vert") != std::string::npos;
            const bool isMask = info.fragmentShaderPath.find("MGFX_MESH_ALPHA_MASK_1") != std::string::npos;
            if (info.alphaBlend) {
                check(!isCompact, "translucent pipeline acquired compact layout");
                if (isMask) ++translucentMask;
            } else if (isCompact) {
                (isMask ? compactMask : compactSolid)++;
            } else {
                (isMask ? fullMask : fullSolid)++;
            }
        }
        check(fullSolid == 4 && compactSolid == (compact ? 4U : 0U), "solid pipeline selection changed");
        check(fullMask == (masked ? 4U : 0U) && compactMask == (masked && compact ? 4U : 0U),
              "opaque mask pipeline selection changed");
        check(translucentMask == 2, "translucent mask pipeline was suppressed");
    };
    const auto checkLanes = [&](MeshPass& pass, bool compact, bool masked) {
        for (auto material : {MaterialExecutionClass::CorePbr, MaterialExecutionClass::ExtendedPbr}) {
            for (bool sided : {false, true}) for (bool useCompact : {false, true}) {
                const auto* solid = pass.meshPipelineFor(Surface::Opaque, sided, plan, useCompact, material);
                const auto* mask = pass.meshPipelineFor(Surface::OpaqueAlphaMask, sided, plan, useCompact, material);
                check(bool(solid) == (!useCompact || compact), "solid lane admission changed");
                check(bool(mask) == (masked && (!useCompact || compact)), "mask lane admission changed");
                if (solid) check(pipelineByObject.contains(solid), "solid lane is not a live pipeline");
                if (mask) check(pipelineByObject.contains(mask), "mask lane is not a live pipeline");
            }
        }
        for (bool sided : {false, true}) {
            const auto* mask = pass.meshPipelineFor(Surface::TranslucentAlphaMask, sided, plan);
            check(mask && pipelineByObject.at(mask).alphaBlend &&
                  pipelineByObject.at(mask).fragmentShaderPath.find("MGFX_MESH_ALPHA_MASK_1") != std::string::npos,
                  "translucent mask lane missing or not masked");
        }
    };
    for (bool compact : {false, true}) for (bool masked : {false, true}) {
        const auto cfg = config(compact, masked);
        const auto first = pipelineRecipes.size();
        MeshPass pass(&context, cfg);
        checkCreated(first, compact, masked, VK_FORMAT_D32_SFLOAT);
        checkLanes(pass, compact, masked);
        const std::array<Request, 1> solidRequest{{{.surface = Surface::Opaque}}};
        auto ready = pass.prepareRecipes(solidRequest, 0);
        check(ready.readiness == Readiness::Ready && ready.newPipelines == 0 &&
              ready.recipes.size() == 1 && ready.recipes[0].loadedIdentityVerified,
              "eager recipe was not ready without new pipelines");
#if !MGFX_ENABLE_IMPLICIT_GBUFFER
        const std::array<Request, 1> implicit{{{.surface = Surface::OpaqueImplicitGBuffer}}};
        check(pass.prepareRecipes(implicit, 0).readiness == Readiness::Refused,
              "disabled implicit recipe was admitted");
#endif
        if (!masked) {
            const std::array<Request, 1> missing{{{.surface = Surface::OpaqueAlphaMask}}};
            check(pass.prepareRecipes(missing, 1).readiness == Readiness::Refused,
                  "disabled mask recipe was admitted");
        }
        const auto* old = pass.meshPipelineFor(Surface::Opaque, false, plan);
        const auto live = pipelineByObject.size();
        const auto unchanged = pass.inspectLiteralReload();
        check(unchanged.preparation.readiness == Readiness::Ready &&
              !unchanged.preparation.contentChanged && unchanged.preparation.newPipelines == 0,
              "unchanged literal reload was not a no-op");
        const auto beforeFormat = pipelineRecipes.size();
        check(pass.preparePipelineFormats(cfg.hdrFormat, VK_FORMAT_D24_UNORM_S8_UINT), "format candidate missing");
        checkCreated(beforeFormat, compact, masked, VK_FORMAT_D24_UNORM_S8_UINT);
        check(pass.meshPipelineFor(Surface::Opaque, false, plan) == old, "format candidate replaced active early");
        pass.commitPreparedPipelineFormats();
        check(pass.depthFormat() == VK_FORMAT_D24_UNORM_S8_UINT && pipelineByObject.size() == live,
              "format publication leaked or retained the wrong generation");
        checkLanes(pass, compact, masked);
        old = pass.meshPipelineFor(Surface::Opaque, false, plan);
        recipeCreationCountdown = 1;
        bool failed = false;
        try { (void)pass.preparePipelineFormats(cfg.hdrFormat, VK_FORMAT_D32_SFLOAT); }
        catch (const std::runtime_error&) { failed = true; }
        recipeCreationCountdown = -1;
        check(failed && pass.depthFormat() == VK_FORMAT_D24_UNORM_S8_UINT &&
              pass.meshPipelineFor(Surface::Opaque, false, plan) == old && pipelineByObject.size() == live,
              "failed format preparation changed active generation");
        fixtureShaderRevision = 1;
        const auto changed = pass.inspectLiteralReload();
        check(changed.preparation.readiness == Readiness::Ready && changed.preparation.contentChanged &&
              changed.preparation.newPipelines > 1, "changed reload inspection failed");
        recipeCreationCountdown = 1;
        failed = false;
        try { (void)pass.buildLiteralReload(changed); } catch (const std::runtime_error&) { failed = true; }
        recipeCreationCountdown = -1;
        check(failed && pass.meshPipelineFor(Surface::Opaque, false, plan) == old && pipelineByObject.size() == live,
              "failed literal reload changed active generation");
        for (auto failure : {VK_ERROR_DEVICE_LOST, VK_ERROR_SURFACE_LOST_KHR}) {
            recipeCreationFailure = failure;
            bool propagated = false;
            try { (void)pass.buildLiteralReload(changed); }
            catch (const vk::VulkanError& error) { propagated = error.result() == failure; }
            recipeCreationFailure = VK_SUCCESS;
            check(propagated && pass.meshPipelineFor(Surface::Opaque, false, plan) == old &&
                  pipelineByObject.size() == live, "native reload failure changed active generation");
        }
        const auto beforeReload = pipelineRecipes.size();
        auto candidate = pass.buildLiteralReload(changed);
        check(candidate && pipelineRecipes.size() - beforeReload == changed.preparation.newPipelines &&
              pass.meshPipelineFor(Surface::Opaque, false, plan) == old, "literal reload was not private");
        pass.swapLiteralReloadPipelines(*candidate);
        check(pass.meshPipelineFor(Surface::Opaque, false, plan) != old && pipelineByObject.contains(old),
              "reload lost active replacement or retained predecessor");
        candidate.reset();
        check(!pipelineByObject.contains(old) && pipelineByObject.size() == live, "reload predecessor did not retire");
        checkLanes(pass, compact, masked);
        fixtureShaderRevision = 0;

        auto reflectionCfg = cfg;
        reflectionCfg.planarReflectionOnly = true;
        reflectionCfg.translucentEnabled = false;
        reflectionCfg.reflectionVertexClipEnabled = true;
        const auto beforeReflection = pipelineRecipes.size();
        MeshPass reflection(&context, reflectionCfg);
        unsigned fallback = 0;
        for (auto i = beforeReflection; i < pipelineRecipes.size(); ++i) {
            const auto& info = pipelineRecipes[i];
            const bool isCompact = info.vertexShaderPath.find("mesh_compact.vert") != std::string::npos;
            check(!isCompact || compact, "reflection acquired disabled compact family");
            if (info.fragmentShaderPath.find("MGFX_MESH_REFLECTION_FRAGMENT_CLIP_1") != std::string::npos) ++fallback;
        }
        check(fallback == (compact ? 2U : 1U), "reflection fallback mask was suppressed");
        const std::array<Request, 1> reflected{{{.surface = Surface::OpaqueAlphaMask, .doubleSided = true}}};
        check(reflection.prepareRecipes(reflected, 0).readiness == Readiness::Ready,
              "reflection fallback mask was not admitted");
    }
    {
        const auto before = pipelineByObject.size();
        recipeCreationCountdown = 1;
        bool failed = false;
        try { MeshPass pass(&context, config(false, false)); }
        catch (const std::runtime_error&) { failed = true; }
        recipeCreationCountdown = -1;
        check(failed && pipelineByObject.size() == before, "failed constructor leaked candidate pipelines");
        for (auto failure : {VK_ERROR_DEVICE_LOST, VK_ERROR_SURFACE_LOST_KHR}) {
            recipeCreationFailure = failure;
            bool propagated = false;
            try { MeshPass pass(&context, config(false, false)); }
            catch (const vk::VulkanError& error) { propagated = error.result() == failure; }
            recipeCreationFailure = VK_SUCCESS;
            check(propagated && pipelineByObject.size() == before, "native constructor failure did not propagate");
        }
    }
    std::puts("Pipeline opt-outs: four configurations, format and literal generations passed");
#elif defined(MGFX_TEST_POLICY_OWNER_FIXTURE)
    {
        vk::DescriptorAllocator descriptors(context, 0, {});
        constexpr VkFormat depthA = VK_FORMAT_D32_SFLOAT;
        constexpr VkFormat depthB = VK_FORMAT_D24_UNORM_S8_UINT;
        const auto checkDepth = [&](PlanarReflectionPass& pass, VkFormat expected, const char* message) {
            check(pass.depthFormat() == expected &&
                  pass.meshPassForRecipePreparation().depthFormat() == expected, message);
        };
        const auto checkRecipes = [](std::size_t first, VkFormat expected, const char* message) {
            check(first < pipelineRecipes.size() &&
                  std::all_of(pipelineRecipes.begin() + first, pipelineRecipes.end(),
                      [expected](const auto& recipe) { return recipe.depthFormat == expected; }), message);
        };
        {
            test::RecordingPolicyOwnerFixture cold(context, descriptors);
            cold.loop.surface.depthFormat = depthA;
            check(cold.m_sceneTargets.acceptedSurface().depthFormat == VK_FORMAT_UNDEFINED,
                  "cold reflection fixture unexpectedly initialized");
            const auto firstRecipe = pipelineRecipes.size();
            try {
                cold.constructEager();
            } catch (const std::invalid_argument& error) {
                // A missing fallback passes UNDEFINED to MeshPass, which rejects it.
                if (std::strcmp(error.what(), "MeshPass requires compatible color/depth/sample formats") != 0)
                    throw;
                throw std::runtime_error("cold reflection lost transport depth");
            }
            check(cold.m_planarReflectionPass != nullptr, "cold reflection lost transport depth");
            auto* const existing = cold.m_planarReflectionPass.get();
            checkDepth(*existing, depthA, "cold reflection lost transport depth");
            checkRecipes(firstRecipe, depthA, "cold reflection lost transport depth");
            cold.loop.surface.depthFormat = depthB;
            cold.constructLazy();
            cold.constructEager();
            check(cold.m_planarReflectionPass.get() == existing, "cold reflection owner changed");
            checkDepth(*existing, depthA, "cold reflection depth changed after repeated requests");
        }
        {
            test::RecordingPolicyOwnerFixture accepted(context, descriptors);
            accepted.loop.surface.depthFormat = depthA;
            SceneTargetShape shape{};
            shape.viewCount = 1;
            shape.viewExtents[0] = {128, 96};
            accepted.m_sceneTargets.initialize(1.0f, shape, 1, accepted.loop.surface);
            accepted.loop.surface.depthFormat = depthB;
            ++accepted.loop.surface.swapchainGeneration;
            const auto firstRecipe = pipelineRecipes.size();
            accepted.constructLazy();
            check(accepted.m_planarReflectionPass != nullptr, "reflection used unaccepted transport depth");
            auto* const existing = accepted.m_planarReflectionPass.get();
            checkDepth(*existing, depthA, "reflection used unaccepted transport depth");
            checkRecipes(firstRecipe, depthA, "reflection used unaccepted transport depth");
            accepted.constructEager();
            accepted.constructLazy();
            check(accepted.m_planarReflectionPass.get() == existing, "accepted reflection owner changed");
            checkDepth(*existing, depthA, "accepted reflection depth changed after repeated requests");
        }
        std::printf("Reflection depth admission: cold and accepted surface cases passed\n");
        unsigned cases = 0;
        const auto verifyBudget = [&](MeshPass& pass, std::uint32_t budget) {
            for (bool multi : {false, true}) {
                context.dev.multiDrawIndirect = multi;
                context.dev.physicalProps.limits.maxDrawIndirectCount = 2;
                const auto count = budget * (multi ? 2U : 1U);
                Drawable::Item item{};
                item.material = 0;
                item.dynamicVbo = reinterpret_cast<VkBuffer>(1);
                item.instanceBuf = reinterpret_cast<VkBuffer>(2);
                item.indirectBuf = reinterpret_cast<VkBuffer>(3);
                item.isIndirect = item.nonIndexedIndirect = true;
                item.indirectStride = sizeof(VkDrawIndirectCommand);
                const auto record = [&](std::uint32_t commands) {
                    item.indirectDrawCount = commands;
                    const std::array<FrameDrawIndex::ItemIndex, 1> indices{0};
                    pass.recordIndexedDraws(VK_NULL_HANDLE, std::span(&item, 1), indices,
                        VK_NULL_HANDLE, true, 0, pbr::kShadowMatrixSpaceCascade, 0, &materials);
                };
                indirectWrites.clear();
                record(count);
                check(indirectWrites.size() == budget, "owner policy lost complete accepted command coverage");
                indirectWrites.clear();
                bool refused = false;
                try { record(count + 1); } catch (const std::length_error&) { refused = true; }
                check(refused && indirectWrites.empty(), "owner recording policy was reset or partially emitted");
                ++cases;
            }
        };
        for (unsigned route = 0; route != 3; ++route) for (const auto budget : {1U, 3U, 7U}) {
            test::RecordingPolicyOwnerFixture owner(context, descriptors);
            owner.m_cfg.indirectDrawRecording.maxCallsPerBatch = budget;
            owner.m_cfg.meshRecipes.enabled = owner.m_cfg.meshRecipes.literalAuthoring = true;
            if (route == 0) owner.constructMain();
            else if (route == 1) owner.constructEager();
            else owner.constructLazy();
            auto& pass = route == 0 ? *owner.m_meshPass : owner.m_planarReflectionPass->meshPassForRecipePreparation();
            verifyBudget(pass, budget);
            if (route != 0) {
                const auto* existing = owner.m_planarReflectionPass.get();
                owner.constructLazy(); owner.constructEager();
                check(owner.m_planarReflectionPass.get() == existing, "reflection owner was constructed twice");
            }
            const std::array<MeshPass::RecipeRequest, 1> requests{{
                {.surface = MeshRecipeSurface::OpaqueAlphaMask, .doubleSided = true}}};
            const auto prepared = pass.prepareRecipes(requests, 1);
            check(prepared.readiness == MeshPass::RecipeReadiness::Ready, "owner fixture recipe was not prepared");
            const auto unchanged = pass.inspectLiteralReload();
            check(unchanged.preparation.readiness == MeshPass::RecipeReadiness::Ready &&
                  !unchanged.preparation.contentChanged && unchanged.preparation.newPipelines == 0,
                  "unchanged owner reload failed");
            verifyBudget(pass, budget);
            fixtureShaderRevision = 1;
            const auto changed = pass.inspectLiteralReload();
            const auto beforeBuild = pipelineRecipes.size();
            check(changed.preparation.readiness == MeshPass::RecipeReadiness::Ready &&
                  changed.preparation.contentChanged && changed.preparation.newPipelines > 0,
                  "changed owner reload inspection failed");
            auto candidate = pass.buildLiteralReload(changed);
            check(candidate && pipelineRecipes.size() - beforeBuild == changed.preparation.newPipelines,
                  "changed owner reload built the wrong number of native slots");
            verifyBudget(*candidate, budget);
            pass.swapLiteralReloadPipelines(*candidate);
            verifyBudget(pass, budget);
            candidate.reset();
            fixtureShaderRevision = 2;
            const auto rejected = pass.inspectLiteralReload();
            check(rejected.preparation.readiness == MeshPass::RecipeReadiness::Refused,
                  "invalid owner reload was accepted");
            verifyBudget(pass, budget);
            fixtureShaderRevision = 0;
        }
        for (bool enabled : {false, true}) {
            test::RecordingPolicyOwnerFixture owner(context, descriptors);
            owner.m_cfg.meshRecipes.enabled = enabled;
            owner.m_cfg.meshRecipes.literalAuthoring = true;
            owner.constructLazy();
            const auto result = owner.m_planarReflectionPass->meshPassForRecipePreparation().inspectLiteralReload();
            check((result.preparation.readiness == MeshPass::RecipeReadiness::Ready) == enabled,
                  "reflection literal authoring ignored recipe enablement");
        }
        test::RecordingPolicyOwnerFixture invalid(context, descriptors);
        invalid.m_cfg.indirectDrawRecording.maxCallsPerBatch = 0;
        const auto before = pipelineRecipes.size();
        bool refused = false;
        try { invalid.constructLazy(); } catch (const std::invalid_argument&) { refused = true; }
        check(refused && !invalid.m_planarReflectionPass && pipelineRecipes.size() == before,
              "invalid owner policy installed a partial reflection owner");
        context.dev.multiDrawIndirect = true;
        context.dev.physicalProps.limits.maxDrawIndirectCount = ~0u;
        std::printf("Owner policy propagation/reload: %u actual recording cases passed\n", cases);
    }
    // This macro selects the isolated owner and depth suite; the general
    // refraction matrix is outside this fixture.
#else
    constexpr auto refraction = pbr::kFeatureFlagRefraction;
    constexpr auto wind = pbr::kFeatureFlagWindSway;

    {
        MeshPass pass(&context, {.hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT,
            .depthFormat = VK_FORMAT_D32_SFLOAT});
        vk::Buffer vertices(context, 64, 0, vk::BufferLocation::HostVisible);
        vk::Buffer indices(context, 128, 0, vk::BufferLocation::HostVisible);
        vk::Mesh geometry(context, &vertices, &indices, 3, 3);
        unsigned cases = 0;
        for (bool indexed : {false, true}) for (bool shadow : {false, true})
        for (bool multi : {false, true}) {
            context.dev.multiDrawIndirect = multi;
            context.dev.physicalProps.limits.maxDrawIndirectCount = 3;
            Drawable::Item item{};
            item.mesh = &geometry; item.material = 0;
            item.instanceBuf = reinterpret_cast<VkBuffer>(2);
            item.indirectBuf = reinterpret_cast<VkBuffer>(3);
            item.isIndirect = true; item.nonIndexedIndirect = !indexed;
            item.indirectOffset = VkDeviceSize{1} << 33;
            item.indirectDrawCount = 7; item.indirectStride = 32;
            const auto record = [&](bool generic, std::uint32_t count) {
                MeshDrawState cache{};
                pass.recordItemDraw(VK_NULL_HANDLE, item, VK_NULL_HANDLE, true, 0, &materials,
                    generic ? item.indirectBuf : VK_NULL_HANDLE, 128, 0,
                    &cache.material, &cache, shadow, 0, pbr::kShadowMatrixSpaceCascade, count);
            };
            const auto verify = [&](std::size_t first, VkDeviceSize offset, unsigned count, unsigned stride) {
                const unsigned limit = multi ? 3 : 1;
                check(indirectWrites.size() - first == (count + limit - 1) / limit,
                      "native indirect calls ignored enabled device limits");
                unsigned emitted = 0;
                for (auto i = first; i < indirectWrites.size(); ++i) {
                    const auto& write = indirectWrites[i];
                    check(write.buffer == item.indirectBuf && write.indexed == indexed && write.stride == stride &&
                          write.offset == offset + VkDeviceSize{emitted} * stride &&
                          write.count > 0 && write.count <= limit,
                          "native indirect partition changed format, coverage or offset");
                    emitted += write.count;
                }
                check(emitted == count, "native indirect split dropped or duplicated commands");
                ++cases;
            };
            auto first = indirectWrites.size(); record(false, 1);
            verify(first, item.indirectOffset, 7, 32);
            if (indexed) {
                item.isIndirect = false; item.cullingIndex = 2;
                first = indirectWrites.size(); record(true, 7);
                verify(first, 128 + 2 * sizeof(VkDrawIndexedIndirectCommand), 7, sizeof(VkDrawIndexedIndirectCommand));
                item.isIndirect = true;
            }
            item.indirectDrawCount = 0;
            first = indirectWrites.size(); record(false, 1);
            check(indirectWrites.size() == first, "zero external commands emitted native work");
            item.indirectDrawCount = 7;
            for (bool missingCapacity : {false, true}) {
                context.dev.multiDrawIndirect = true;
                context.dev.physicalProps.limits.maxDrawIndirectCount = missingCapacity ? 0 : 3;
                item.indirectOffset = missingCapacity ? 0 : std::numeric_limits<VkDeviceSize>::max() - 3;
                first = indirectWrites.size(); bool refused = false;
                try { record(false, 1); } catch (const std::invalid_argument&) { refused = true; }
                check(refused && indirectWrites.size() == first,
                      "invalid indirect interval/capability dispatched partial native draws");
            }
        }
        context.dev.multiDrawIndirect = true;
        context.dev.physicalProps.limits.maxDrawIndirectCount = ~0u;
        std::printf("Native indirect dispatcher: %u format/route/device cases passed\n", cases);
    }

    {
        // Test the real final emitter, not a reimplementation of its budget rule.
        vk::Buffer vertices(context, 64, 0, vk::BufferLocation::HostVisible);
        vk::Buffer indices(context, 128, 0, vk::BufferLocation::HostVisible);
        vk::Mesh geometry(context, &vertices, &indices, 3, 3);
        unsigned cases = 0;
        for (const std::uint32_t budget : {4096U, 3U}) {
            MeshPassConfig cfg{.hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT,
                               .depthFormat = VK_FORMAT_D32_SFLOAT};
            if (budget != 4096U) cfg.indirectDrawRecording.maxCallsPerBatch = budget;
            MeshPass pass(&context, cfg);
            for (bool shadow : {false, true}) for (unsigned route = 0; route < 3; ++route)
            for (bool multi : {false, true}) {
                context.dev.multiDrawIndirect = multi;
                context.dev.physicalProps.limits.maxDrawIndirectCount = 2;
                const std::uint32_t limit = multi ? 2U : 1U;
                const auto acceptedCount = budget * limit;
                Drawable::Item item{};
                item.mesh = &geometry; item.material = 0;
                item.instanceBuf = reinterpret_cast<VkBuffer>(2);
                item.indirectBuf = reinterpret_cast<VkBuffer>(3);
                item.isIndirect = route != 2; item.nonIndexedIndirect = route == 0;
                item.cullingIndex = 2;
                item.indirectOffset = VkDeviceSize{1} << 33; item.indirectStride = 32;
                const auto record = [&](std::uint32_t count) {
                    item.indirectDrawCount = count;
                    MeshDrawState cache{};
                    pass.recordItemDraw(VK_NULL_HANDLE, item, VK_NULL_HANDLE, true, 0, &materials,
                        route == 2 ? item.indirectBuf : VK_NULL_HANDLE, 128, 0,
                        &cache.material, &cache, shadow, 0, pbr::kShadowMatrixSpaceCascade,
                        route == 2 ? count : 1U);
                };
                auto first = indirectWrites.size();
                record(acceptedCount);
                check(indirectWrites.size() - first == budget, "call budget counted commands instead of native calls");
                const auto start = route == 2 ? 128 + 2 * sizeof(VkDrawIndexedIndirectCommand) : item.indirectOffset;
                const auto stride = route == 2 ? sizeof(VkDrawIndexedIndirectCommand) : item.indirectStride;
                std::uint32_t covered = 0;
                for (auto i = first; i < indirectWrites.size(); ++i) {
                    const auto& w = indirectWrites[i];
                    check(w.buffer == item.indirectBuf && w.indexed == (route != 0)
                        && w.offset == start + VkDeviceSize{covered} * stride
                        && w.stride == stride && w.count == limit,
                        "budgeted native recording changed command coverage");
                    covered += w.count;
                }
                check(covered == acceptedCount, "budgeted native recording lost commands");
                first = indirectWrites.size();
                bool refused = false;
                try { record(acceptedCount + 1U); }
                catch (const std::length_error&) { refused = true; }
                check(refused, "over-budget batch was not refused");
                check(indirectWrites.size() == first, "over-budget batch emitted partial native draws");
                if (route != 2) {
                    record(0);
                    check(indirectWrites.size() == first, "empty external batch emitted native work");
                }
                ++cases;
                // Captured native calls are fixture evidence, not an accumulating workload.
                indirectWrites.clear();
            }
        }
        MeshPassConfig invalid{};
        invalid.indirectDrawRecording.maxCallsPerBatch = 0;
        const auto before = pipelineRecipes.size();
        bool refused = false;
        try { MeshPass pass(&context, invalid); }
        catch (const std::invalid_argument&) { refused = true; }
        check(refused && pipelineRecipes.size() == before, "zero call policy constructed native pipelines");
        context.dev.multiDrawIndirect = true;
        context.dev.physicalProps.limits.maxDrawIndirectCount = ~0u;
        std::printf("Native indirect call budget: %u real main/shadow/route/device cases and zero policy passed\n", cases);
    }

    {
        MeshPass pass(&context, {.hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT,
            .depthFormat = VK_FORMAT_D32_SFLOAT});
        MeshDrawState state{};
        Drawable::Item item{};
        item.material = 0;
        item.dynamicVbo = reinterpret_cast<VkBuffer>(1);
        item.instanceBuf = reinterpret_cast<VkBuffer>(2);
        item.indirectBuf = reinterpret_cast<VkBuffer>(3);
        item.isIndirect = item.nonIndexedIndirect = true;
        item.indirectDrawCount = 1;
        item.indirectStride = sizeof(VkDrawIndirectCommand);
        item.groupModel = math::mat4(1.0f);
        item.baseColorTint = math::vec4(0.2f, 0.3f, 0.4f, 1.0f);
        item.extraData = math::vec4(0.1f);
        item.featureFlags = wind;
        const auto layout = reinterpret_cast<VkPipelineLayout>(44);
        constexpr auto modelBytes = static_cast<std::uint32_t>(offsetof(pbr::MeshPushConstantBlock, baseColor));
        constexpr auto blockBytes = static_cast<std::uint32_t>(sizeof(pbr::MeshPushConstantBlock));
        constexpr auto tailBytes = blockBytes - modelBytes;
        unsigned verified = 0;
        auto record = [&](std::uint32_t expectedOffset, std::uint32_t expectedSize,
                          bool shadow = false, std::uint32_t matrixIndex = 0,
                          std::uint32_t matrixSpace = pbr::kShadowMatrixSpaceCascade) {
            const auto beforeWrites = pushWrites.size();
            const auto beforeDraws = indirectDraws;
            pass.recordItemDraw(VK_NULL_HANDLE, item, layout, true, 0, &materials,
                VK_NULL_HANDLE, 0, 0, &state.material, &state, shadow, matrixIndex, matrixSpace);
            check(indirectDraws == beforeDraws + 1, "push caching dropped an admitted draw");
            check(pushWrites.size() == beforeWrites + (expectedSize ? 1U : 0U),
                  "wrong push constant write count");
            if (expectedSize) {
                const auto& write = pushWrites.back();
                check(write.layout == layout && write.offset == expectedOffset && write.size == expectedSize,
                      "wrong push constant upload range");
            }
            check(state.hasPushConstants && std::memcmp(&pushed, &state.lastPushConstants, blockBytes) == 0,
                  "applied push bytes disagree with cached state");
            check(pushed.modelMatrix == item.groupModel && pushed.baseColor == item.baseColorTint &&
                  pushed.renderMode == static_cast<std::uint32_t>(item.renderMode) &&
                  pushed.extraData == item.extraData &&
                  pushed.featureFlags == (item.featureFlags | (item.hasSkinning ? pbr::kFeatureFlagSkinning : 0U)) &&
                  pushed.shadowCascadeIdx == (shadow ? matrixIndex : 0U) &&
                  pushed.shadowMatrixSpace == (shadow ? matrixSpace : pbr::kShadowMatrixSpaceCascade),
                  "partial update corrupted the complete applied push block");
            ++verified;
        };
        pushed = {};
        record(0, blockBytes);                  // No accepted cache yet.
        record(0, 0);                           // Identical draw still records.
        item.baseColorTint.x = 0.7f;
        record(modelBytes, tailBytes);          // Keep the model prefix intact.
        item.extraData.z = 0.8f;
        record(modelBytes, tailBytes);
        item.groupModel[3].x = 4.0f;
        record(0, modelBytes);                  // Keep the tail intact.
        item.groupModel[3].y = 5.0f;
        item.baseColorTint.z = 0.9f;
        record(0, blockBytes);                  // Both regions changed.
        item.renderMode = pbr::RenderMode::Unlit;
        record(modelBytes, tailBytes);
        item.hasSkinning = true;
        record(modelBytes, tailBytes);
        record(modelBytes, tailBytes, true, 2, pbr::kShadowMatrixSpaceAtlas);
        record(modelBytes, tailBytes);          // Restore the main-view union interpretation.
        state = {};
        record(0, blockBytes);                  // A new playback cannot inherit native bytes.
        const auto firstTransformWrite = pushWrites.size();
        for (unsigned i = 0; i < 16; ++i) {
            item.groupModel[3].x = 100.0f + i;
            record(0, modelBytes);
        }
        std::uint32_t transformBytes = 0;
        for (auto i = firstTransformWrite; i < pushWrites.size(); ++i) transformBytes += pushWrites[i].size;
        check(transformBytes == 16 * modelBytes, "transform-only stream uploaded unchanged tails");
        std::printf("Push ranges: %u actual recordings verified; transform stream %u bytes (full blocks %u)\n",
                    verified, transformBytes, 16 * blockBytes);
    }

    {
        MeshPass pass(&context, {.hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT,
            .depthFormat = VK_FORMAT_D32_SFLOAT,
            .viewSetLayout = reinterpret_cast<VkDescriptorSetLayout>(1),
            .materialSetLayout = reinterpret_cast<VkDescriptorSetLayout>(2),
            .translucentEnabled = true, .allowLiteralReload = true});
        using Request = MeshPass::RecipeRequest;
        using Surface = MeshPass::MeshSurfacePass;
        using Readiness = MeshPass::RecipeReadiness;
        const std::array requests{Request{.surface = Surface::OpaqueAlphaMask},
            Request{.surface = Surface::Opaque},
            Request{.surface = Surface::OpaqueAlphaMask}};
        const auto live = pipelineByObject.size();
        const auto created = pipelineRecipes.size();
        const auto ready = pass.prepareRecipes(requests, 0);
        check(ready.readiness == Readiness::Ready && ready.newPipelines == 0 &&
              ready.recipes.size() == requests.size() && pipelineByObject.size() == live &&
              pipelineRecipes.size() == created &&
              std::all_of(ready.recipes.begin(), ready.recipes.end(),
                  [](const auto& recipe) { return recipe.loadedIdentityVerified; }),
              "eager recipes were not reused with their loaded identities");
        FrameRenderPlan plan{};
        const auto* old = pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan);
        check(old && pass.lateRecipeAdmissions() == 0, "eager masked lane was unavailable");
        const auto unchanged = pass.inspectLiteralReload();
        check(unchanged.preparation.readiness == Readiness::Ready &&
              !unchanged.preparation.contentChanged && unchanged.preparation.newPipelines == 0,
              "unchanged reload inspection was not a no-op");
        missingRecipeShader = true;
        const auto missing = pass.inspectLiteralReload();
        missingRecipeShader = false;
        check(missing.preparation.readiness == Readiness::Refused &&
              pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan) == old &&
              pipelineByObject.size() == live, "missing reload shader displaced active pipelines");
        fixtureShaderRevision = 1;
        const auto changed = pass.inspectLiteralReload();
        check(changed.preparation.readiness == Readiness::Ready && changed.preparation.contentChanged &&
              changed.preparation.newPipelines > 1 && pipelineRecipes.size() == created,
              "changed reload inspection constructed native pipelines");
        recipeCreationCountdown = 1;
        bool failed = false;
        try { (void)pass.buildLiteralReload(changed); } catch (const std::runtime_error&) { failed = true; }
        recipeCreationCountdown = -1;
        check(failed && pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan) == old &&
              pipelineByObject.size() == live, "failed reload displaced active pipelines");
        for (const auto failure : {VK_ERROR_DEVICE_LOST, VK_ERROR_SURFACE_LOST_KHR}) {
            recipeCreationFailure = failure;
            bool propagated = false;
            try { (void)pass.buildLiteralReload(changed); }
            catch (const vk::VulkanError& error) { propagated = error.result() == failure; }
            recipeCreationFailure = VK_SUCCESS;
            check(propagated && pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan) == old &&
                  pipelineByObject.size() == live, "reload swallowed native loss or displaced active pipelines");
        }
        auto candidate = pass.buildLiteralReload(changed);
        check(candidate && pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan) == old,
              "reload was not privately prepared");
        pass.swapLiteralReloadPipelines(*candidate);
        check(pass.meshPipelineFor(Surface::OpaqueAlphaMask, false, plan) != old &&
              pipelineByObject.contains(old), "reload did not retain the old in-flight pipeline");
        candidate.reset();
        check(!pipelineByObject.contains(old) && pipelineByObject.size() == live,
              "retired reload pipelines were not released");
        fixtureShaderRevision = 0;
    }

    // All readiness gates remain independent; ordinary alpha blending is not
    // permission to copy/sample the opaque scene. Future capable routes remain usable.
    for (unsigned bits = 0; bits < 64; ++bits) {
        FramePassAdmissionInput input{};
        input.hasTranslucentDraws = bits & 1;
        input.translucentPipelinesAvailable = bits & 2;
        input.refractionPipelinesAvailable = bits & 4;
        input.opaqueSceneCaptureOwned = bits & 8;
        input.refractionRuntimeResourcesAvailable = bits & 16;
        input.cascadedShadowsOwned = input.shadowPipelinesAvailable = bits & 32;
        const auto admission = resolveFramePassAdmission(input);
        check(admission.translucentEnabled == ((bits & 3) == 3), "alpha blend admission changed");
        check(admission.refractionEnabled == ((bits & 31) == 31), "refraction readiness gate bypassed");
        check(admission.shadowsEnabled == bool(bits & 32), "shadow admission changed");

        // When no drawn item actually consumes refraction (hasRefractionConsumers == false),
        // refractionEnabled must be suppressed with NoFrameConsumer when all other
        // readiness gates are satisfied.
        input.hasRefractionConsumers = false;
        const auto noConsumerAdmission = resolveFramePassAdmission(input);
        check(!noConsumerAdmission.refractionEnabled, "refraction enabled without consumer draw");
        if ((bits & 31) == 31) {
            check(noConsumerAdmission.reasons.refraction == FramePassFeatureReason::NoFrameConsumer,
                  "expected NoFrameConsumer when readiness is satisfied without consumer");
        }
    }
    check(!MeshFragmentPolicy{0}.maySampleOpaqueScene(), "stage 0 cannot refract");
    check(MeshFragmentPolicy{3}.maySampleOpaqueScene(), "future full path must remain conservative");
    check(!MeshFragmentPolicy{4}.maySampleOpaqueScene(), "bounded pair must not refract");
    check(!MeshFragmentPolicy{99}.maySampleOpaqueScene(), "unqualified stage must not acquire a consumer");

    for (auto probe : {MeshAmbientProbe::Stable, MeshAmbientProbe::Zero,
                       MeshAmbientProbe::AnalyticalSky, MeshAmbientProbe::EnvironmentIrradiance}) {
        pipelineRecipes.clear();
        MeshPass pass(&context, {.hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT,
            .depthFormat = VK_FORMAT_D32_SFLOAT, .viewSetLayout = VK_NULL_HANDLE,
            .materialSetLayout = VK_NULL_HANDLE, .translucentEnabled = true, .ambientProbe = probe});
        check(pass.translucentPipelinesAvailable(), "fixture must have translucent pipelines");
        check(!pass.refractionPipelinesAvailable(), "current fragment variant has no refraction consumer");
        const auto stage = resolveMeshFragmentPolicy(probe != MeshAmbientProbe::Stable).lightingStage;
        check(stage == (probe == MeshAmbientProbe::Stable ? 1U : 2U), "variant selection changed");
        check(pipelineRecipes.size() == 6, "eager solid opaque (4) + translucent (2) mesh variants must be created up front without unused specialist pipelines");
        for (const auto& recipe : pipelineRecipes) {
            const char* probeWord = probe == MeshAmbientProbe::Zero ? "3"
                : probe == MeshAmbientProbe::AnalyticalSky ? "1" : "2";
            if (probe == MeshAmbientProbe::Stable) {
                check(recipe.fragmentShaderPath.find("MGFX_MESH_AMBIENT_PROBE") == std::string::npos,
                      "stable lighting acquired a diagnostic ambient producer");
            } else {
                check(recipe.fragmentShaderPath.find(std::string(".MGFX_MESH_AMBIENT_PROBE_") + probeWord + ".")
                          != std::string::npos,
                      "ambient probe selected the wrong shader specialization");
            }
            check(recipe.fragmentShaderPath.find(".MGFX_MESH_LIGHTING_STAGE_" + std::to_string(stage) + ".")
                    != std::string::npos, "capability disagrees with selected shader artifact");
            check(recipe.fragmentShaderPath.find("MGFX_MESH_ALPHA_MASK") == std::string::npos,
                  "eager solid/translucent variants must keep Early-Z (MGFX_MESH_ALPHA_MASK=0)");
            check(recipe.vertexShaderPath.find("MGFX_MESH_LIGHTING_STAGE") == std::string::npos,
                  "fragment defines leaked into vertex variant");
            check(recipe.vertexShaderPath.find("MGFX_MESH_REFLECTION_CLIP") == std::string::npos,
                  "ordinary main-view pipeline acquired reflection clipping");
        }
        FramePassAdmissionInput input{};
        input.hasTranslucentDraws = input.opaqueSceneCaptureOwned =
            input.refractionRuntimeResourcesAvailable = true;
        input.translucentPipelinesAvailable = pass.translucentPipelinesAvailable();
        input.refractionPipelinesAvailable = pass.refractionPipelinesAvailable();
        const auto admission = resolveFramePassAdmission(input);
        FrameRenderPlan plan{};
        plan.translucentEnabled = admission.translucentEnabled;
        plan.refractionEnabled = admission.refractionEnabled;
        Drawable::Item item{};
        item.material = 0;
        item.translucent = true;
        item.usesRefraction = true;
        item.featureFlags = refraction | wind; // A drawable tries to bypass admission.
        std::vector<Drawable::Item> items{item};
        for (bool doubleSided : {false, true}) {
            items[0].doubleSided = doubleSided;
            for (unsigned view = 0; view < 2; ++view) {
                const auto before = pushes;
                pass.playbackTranslucentMainPass(VK_NULL_HANDLE, VK_NULL_HANDLE, items, plan,
                    {960, 1080}, {static_cast<int>(view * 960), 0}, &materials);
                check(pushes == before + 1, "ordinary translucent draw was omitted");
                check(!(pushed.featureFlags & refraction), "draw flag bypassed rejected pass admission");
                check(pushed.featureFlags & wind, "unrelated feature flag was removed");
            }
        }
        // Verify the actual playback accepts the pass-owned bit only for items
        // that actually consume refraction when plan.refractionEnabled is true.
        plan.refractionEnabled = true;
        pass.playbackTranslucentMainPass(VK_NULL_HANDLE, VK_NULL_HANDLE, items, plan,
            {1920, 1080}, {0, 0}, &materials);
        check(pushed.featureFlags & refraction, "admitted pass flag was lost");

        // Fast surface-only water draws explicitly suppress refraction sampling.
        items[0].featureFlags = refraction | wind | pbr::kFeatureFlagWaterSurfaceOnly;
        pass.playbackTranslucentMainPass(VK_NULL_HANDLE, VK_NULL_HANDLE, items, plan,
            {1920, 1080}, {0, 0}, &materials);
        check(!(pushed.featureFlags & refraction), "surface-only water draw must suppress refraction bit");
        check((pushed.featureFlags & pbr::kFeatureFlagWaterSurfaceOnly) != 0U,
              "surface-only water flag must be preserved");

        items[0].usesRefraction = false;
        items[0].featureFlags = wind;
        pass.playbackTranslucentMainPass(VK_NULL_HANDLE, VK_NULL_HANDLE, items, plan,
            {1920, 1080}, {0, 0}, &materials);
        check(!(pushed.featureFlags & refraction), "non-refractive translucent item acquired refraction bit");

        plan.refractionEnabled = false;
        items[0].translucent = false;
        pass.playbackOpaqueMainPass(VK_NULL_HANDLE, VK_NULL_HANDLE, items, plan,
            {1920, 1080}, {0, 0}, &materials);
        check(!(pushed.featureFlags & refraction), "opaque draw acquired refraction sampling");
        check(pipelineRecipes.size() == 6, "solid opaque draw must reuse eager Early-Z pipeline without spawning specialist pipelines");

        // Lazy AlphaMask pipeline creation on demand:
        items[0].alphaTestedShadow = true;
        pass.playbackOpaqueMainPass(VK_NULL_HANDLE, VK_NULL_HANDLE, items, plan,
            {1920, 1080}, {0, 0}, &materials);
        check(pipelineRecipes.size() == 7, "alpha-masked opaque draw must lazily instantiate one MGFX_MESH_ALPHA_MASK=1 pipeline");
        check(pipelineRecipes.back().fragmentShaderPath.find(".MGFX_MESH_ALPHA_MASK_1.") != std::string::npos,
              "alpha-masked pipeline must select MGFX_MESH_ALPHA_MASK=1 variant");

        // Lazy ImplicitGBuffer pipeline creation on demand:
        items[0].alphaTestedShadow = false;
        items[0].renderMode = pbr::RenderMode::ImplicitGBufferInjection;
        pass.playbackOpaqueMainPass(VK_NULL_HANDLE, VK_NULL_HANDLE, items, plan,
            {1920, 1080}, {0, 0}, &materials);
        check(pipelineRecipes.size() == 8, "implicit G-buffer draw must lazily instantiate one implicit_gbuffer.frag pipeline");
        check(pipelineRecipes.back().fragmentShaderPath.find("shaders/implicit_gbuffer.frag") != std::string::npos,
              "implicit G-buffer pipeline must select dedicated implicit_gbuffer.frag");
    }

    const auto reflectionConfig = [] {
        MeshPassConfig cfg{};
        cfg.hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        cfg.depthFormat = VK_FORMAT_D32_SFLOAT;
        cfg.clusteredStudioPbr = true;
        cfg.planarReflectionOnly = true;
        cfg.reflectionVertexClipEnabled = true;
        return cfg;
    };
    const auto playReflection = [&](MeshPass& pass, bool compact, bool twoSided, bool masked) {
        Drawable::Item item{};
        item.material = 0;
        item.viewMask = kDrawViewReflection;
        item.featureFlags = wind;
        item.isCompact = compact;
        item.doubleSided = twoSided;
        item.alphaTestedShadow = masked;
        // A device-free GPU-authored draw exercises the real recording path
        // without constructing a native mesh or reading instance contents.
        item.dynamicVbo = reinterpret_cast<VkBuffer>(1);
        item.indirectBuf = reinterpret_cast<VkBuffer>(2);
        item.isIndirect = true;
        item.nonIndexedIndirect = true;
        item.indirectDrawCount = 1;
        const auto before = pushes;
        const auto beforeDraw = indirectDraws;
        pass.playbackPlanarReflection(VK_NULL_HANDLE, VK_NULL_HANDLE, {item},
                                      {1920,1080}, &materials, true);
        check(pushes == before + 1, "reflection item not recorded exactly once");
        check(indirectDraws == beforeDraw + 1, "reflection native draw was not recorded exactly once");
        check((pushed.featureFlags & wind) != 0, "reflection lost unrelated feature flags");
    };
    const auto verifyLegacy = [&] (bool compact, bool twoSided) {
        check(boundRecipe.vertexShaderPath.find("MGFX_MESH_REFLECTION_CLIP") == std::string::npos,
              "fallback must use a vertex shader without clip-distance capability");
        check(boundRecipe.vertexShaderPath.find(compact ? "mesh_compact.vert" : "mesh.vert") != std::string::npos,
              "fallback changed the vertex layout");
        check(boundRecipe.fragmentShaderPath.find(".MGFX_MESH_ALPHA_MASK_1.") != std::string::npos,
              "fallback must retain fragment clipping");
        check(boundRecipe.cullMode == VK_CULL_MODE_NONE && boundRecipe.frontFace == VK_FRONT_FACE_CLOCKWISE,
              "fallback changed reflected facing semantics");
        check(bool(pushed.featureFlags & pbr::kFeatureFlagReflectionSingleSided) == !twoSided,
              "fallback reflected-face rejection flag mismatch");
    };

    pipelineRecipes.clear(); clipRecipeAttempts = 0;
    {
        MeshPass pass(&context, reflectionConfig());
        check(pipelineRecipes.empty(), "reflection-only owner eagerly built general pipelines");
        for (bool compact : {false, true}) for (bool twoSided : {false, true}) {
            const auto attempts = clipRecipeAttempts;
            playReflection(pass, compact, twoSided, false);
            check(clipRecipeAttempts == attempts + 1, "solid clip recipe was not built once per slot");
            check(boundRecipe.vertexShaderPath.find(compact ? "mesh_compact.vert" : "mesh.vert") != std::string::npos,
                  "solid clip recipe changed vertex layout");
            check(boundRecipe.vertexShaderPath.find(".MGFX_MESH_REFLECTION_CLIP_1.") != std::string::npos &&
                  boundRecipe.vertexShaderPath.find(".MGFX_MESH_STABLE_BASE_1.") != std::string::npos &&
                  boundRecipe.vertexShaderPath.find(".MGFX_MESH_WRITE_VELOCITY_0.") != std::string::npos,
                  "solid reflection vertex artifact lacks expected defines");
            check(boundRecipe.vertexShaderPath.find("MGFX_MESH_LIGHTING_STAGE") == std::string::npos,
                  "fragment lighting define leaked into reflection vertex artifact");
            check(boundRecipe.fragmentShaderPath.find(".MGFX_MESH_LIGHTING_STAGE_3.") != std::string::npos &&
                  boundRecipe.fragmentShaderPath.find("MGFX_MESH_ALPHA_MASK") == std::string::npos &&
                  boundRecipe.fragmentShaderPath.find(".MGFX_MESH_WRITE_NORMAL_GBUFFER_0.") != std::string::npos,
                  "solid reflection must use the HDR-only early-depth stage-3 fragment");
            check(boundRecipe.frontFace == VK_FRONT_FACE_CLOCKWISE &&
                  boundRecipe.cullMode == (twoSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_FRONT_BIT),
                  "solid reflection culling or front-face interpretation changed");
            check(boundRecipe.depthTest && boundRecipe.depthWrite && boundRecipe.additionalColorFormats.empty(),
                  "solid reflection attachment/depth recipe changed");
            check(!(pushed.featureFlags & pbr::kFeatureFlagReflectionSingleSided),
                  "hardware-culled reflection retained fragment-face rejection");
            playReflection(pass, compact, twoSided, false);
            check(clipRecipeAttempts == attempts + 1, "solid clip recipe was rebuilt on reuse");
            playReflection(pass, compact, twoSided, true);
            verifyLegacy(compact, twoSided);
        }
        check(clipRecipeAttempts == 4, "expected four independent reflection clip recipes");
    }

    pipelineRecipes.clear(); clipRecipeAttempts = 0;
    {
        auto cfg = reflectionConfig(); cfg.reflectionVertexClipEnabled = false;
        MeshPass pass(&context, cfg);
        for (bool compact : {false, true}) for (bool twoSided : {false, true}) {
            playReflection(pass, compact, twoSided, false);
            verifyLegacy(compact, twoSided);
        }
        check(clipRecipeAttempts == 0, "disabled capability attempted clip shader creation");
    }

    pipelineRecipes.clear(); clipRecipeAttempts = 0;
    {
        MeshPass pass(&context, reflectionConfig());
        clipFailure = ClipFailure::Ordinary;
        playReflection(pass, false, false, false);
        verifyLegacy(false, false);
        check(clipRecipeAttempts == 1, "ordinary failure did not try the requested recipe");
        clipFailure = ClipFailure::None;
        playReflection(pass, false, false, false);
        verifyLegacy(false, false);
        check(clipRecipeAttempts == 1, "failed recipe was retried instead of cached as unavailable");
        playReflection(pass, false, true, false);
        check(clipRecipeAttempts == 2 &&
              boundRecipe.vertexShaderPath.find("MGFX_MESH_REFLECTION_CLIP_1") != std::string::npos,
              "failure of one recipe poisoned a different slot");
    }
    for (const auto failure : {ClipFailure::DeviceLost, ClipFailure::SurfaceLost}) {
        MeshPass pass(&context, reflectionConfig());
        clipFailure = failure;
        bool propagated = false;
        try { playReflection(pass, false, false, false); }
        catch (const vk::VulkanError& error) {
            propagated = error.result() == (failure == ClipFailure::DeviceLost
                ? VK_ERROR_DEVICE_LOST : VK_ERROR_SURFACE_LOST_KHR);
        }
        clipFailure = ClipFailure::None;
        check(propagated, "native device/surface loss was swallowed by reflection fallback");
    }
    std::puts("Refraction admission: readiness matrix, actual variants, alpha playback and pass-owned flags passed");
#endif
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Refraction admission failed: %s\n", error.what());
    return 1;
}
