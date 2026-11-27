// Option D2 contract:
//   1. OpaqueUnlitTextured Domain 2D_ARRAY planning & MaterialLibrary classification:
//      admits >=2 compatible unlit textured static materials into a separate
//      VK_IMAGE_VIEW_TYPE_2D_ARRAY group while excluding DigitalPanel, alpha-masked,
//      analyticUnlitGuides, auxiliary-textured, and mismatched extent/format inputs.
//   2. DrawQueue / FrameDrawIndex / MeshDrawCoalescing / MeshPass routing:
//      routes OpaqueUnlitTextured domain-array Rigid32+Affine64 & Canonical+Affine64
//      items to textured-unlit domain-array pipelines and keeps contiguous
//      compatible draws coalesced into a single vkCmdDrawIndexedIndirect span
//      without altering StaticAffineInstance64 (64B) or RigidVertex32 (32B).
//   3. Early-Z / Adreno 740 LRZ bucket order & coarse 4-band depth sorting:
//      schedules CorePbr & ExtendedPbr foreground buckets before OpaqueUnlit*
//      backdrop buckets and sorts distinct per-material state runs front-to-back
//      across 4 coarse bands (<6m, 6..18m, 18..45m, >45m) without splitting
//      same-material multi-draw-indirect spans.

#include "mgfx/DrawQueue.h"
#include "mgfx/Drawable.h"
#include "mgfx/FrameDrawIndex.h"
#include "mgfx/FrameRenderPlan.h"
#include "mgfx/MaterialLibrary.h"
#include "mgfx/MeshShaderRecipe.h"
#include "mgfx/ViewOrchestrator.h"
#include "mgfx/pbr/Material.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/TexturePayload.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Instance.h"
#include "mgfx/vk/Mesh.h"
#include "mgfx/vk/Pipeline.h"

#include "MeshDrawCoalescing.h"
#include "MeshPass.h"
#include "scene_adopt/DomainTextureArrayPlanner.h"
#include "scene_adopt/TextureAdoptionPlan.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {

using namespace mgfx;

void expect(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

struct ScopedDescriptorLayout {
    VkDevice device = VK_NULL_HANDLE;
    VkDescriptorSetLayout handle = VK_NULL_HANDLE;
    ~ScopedDescriptorLayout() {
        if (device != VK_NULL_HANDLE && handle != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, handle, nullptr);
        }
    }
};

scene::TextureSource makeRgba8Texture(std::uint32_t width,
                                      std::uint32_t height,
                                      std::uint8_t tag,
                                      scene::TextureSource::Filter filter =
                                          scene::TextureSource::Filter::Linear) {
    scene::TextureSource ts{};
    ts.role = scene::TextureSource::Role::Color;
    ts.mag = filter;
    ts.min = filter;
    ts.mip = scene::TextureSource::MipFilter::Disabled;
    ts.wrapU = scene::TextureSource::Wrap::Repeat;
    ts.wrapV = scene::TextureSource::Wrap::Repeat;
    const std::size_t pixelBytes = static_cast<std::size_t>(width) * height * 4u;
    std::vector<std::uint8_t> bytes(pixelBytes);
    for (std::size_t i = 0; i < pixelBytes; i += 4u) {
        bytes[i + 0u] = tag;
        bytes[i + 1u] = static_cast<std::uint8_t>(tag ^ 0x55u);
        bytes[i + 2u] = 192u;
        bytes[i + 3u] = 255u;
    }
    std::vector<scene::TextureMipSlice> mips{
        scene::TextureMipSlice{
            .level = 0u,
            .width = width,
            .height = height,
            .offset = 0u,
            .size = pixelBytes,
        },
    };
    ts.preparedPayload = std::make_shared<scene::TexturePayload>(
        scene::TexturePayload::fromPreparedMipData(
            scene::TexturePayloadFormat::Rgba8Srgb,
            scene::TextureSource::Role::Color,
            width, height, std::move(bytes), std::move(mips)));
    return ts;
}

scene::MeshData makeQuadMesh(float zOffset) {
    scene::MeshData mesh{};
    mesh.vertices.resize(3);
    mesh.indices = {0, 1, 2};
    mesh.vertices[0].position = {0.0f, 0.0f, zOffset};
    mesh.vertices[1].position = {1.0f, 0.0f, zOffset};
    mesh.vertices[2].position = {0.0f, 1.0f, zOffset};
    for (auto& v : mesh.vertices) {
        v.normal = {0.0f, 0.0f, 1.0f};
        v.uv = {0.5f, 0.5f};
        v.color = {1.0f, 1.0f, 1.0f, 1.0f};
        v.tangent = {1.0f, 0.0f, 0.0f, 1.0f};
    }
    return mesh;
}

std::shared_ptr<vk::Image> make2DTexture(vk::Context& ctx, std::uint32_t width,
                                         std::uint32_t height, VkFormat fmt) {
    vk::Image::CreateInfo info{};
    info.width = width;
    info.height = height;
    info.format = fmt;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    info.generateMips = false;
    info.explicitMipLevels = 1u;
    return std::make_shared<vk::Image>(ctx, info);
}

std::shared_ptr<vk::Image> make2DArrayTexture(vk::Context& ctx, std::uint32_t width,
                                              std::uint32_t height, std::uint32_t layers,
                                              VkFormat fmt) {
    vk::Image::CreateInfo info{};
    info.width = width;
    info.height = height;
    info.format = fmt;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    info.generateMips = false;
    info.explicitMipLevels = 1u;
    info.arrayLayers = layers;
    info.force2DArrayView = true;
    return std::make_shared<vk::Image>(ctx, info);
}

void verifyAbiSizes() {
    static_assert(sizeof(vk::StaticAffineInstance64) == 64u,
                  "StaticAffineInstance64 must remain 64 bytes");
    static_assert(sizeof(vk::RigidVertex32) == 32u,
                  "RigidVertex32 must remain 32 bytes");
    static_assert(static_cast<std::size_t>(FrameDrawIndex::OpaqueBucket::Count) == 16u,
                  "OpaqueBucket::Count must remain 16");
    static_assert(sizeof(DomainMaterialArrayUBO) ==
                  kMaxDomainArrayMaterialSlices * sizeof(pbr::PackedMaterialUBO),
                  "DomainMaterialArrayUBO slice stride must match PackedMaterialUBO");
}

void verifyDomainPlannerAndMaterialClassification(vk::Context& ctx,
                                                  VkDescriptorSetLayout materialSetLayout) {
    // 1. Predicate-level checks.
    {
        scene::MaterialDef validUnlit{};
        validUnlit.unlit = true;
        validUnlit.alphaMode = scene::AlphaMode::Opaque;
        validUnlit.baseColor = 0;
        expect(scene_adopt::isOpaqueUnlitTexturedDomainArrayCandidate(validUnlit),
               "OpaqueUnlitTextured static candidate must be admitted");

        auto masked = validUnlit;
        masked.alphaMode = scene::AlphaMode::Mask;
        expect(!scene_adopt::isOpaqueUnlitTexturedDomainArrayCandidate(masked),
               "Alpha-masked unlit material must be excluded from domain array");

        auto guide = validUnlit;
        guide.analyticUnlitGuides = true;
        expect(!scene_adopt::isOpaqueUnlitTexturedDomainArrayCandidate(guide),
               "analyticUnlitGuides material must be excluded from domain array");

        auto aux = validUnlit;
        aux.emissive = 1;
        expect(!scene_adopt::isOpaqueUnlitTexturedDomainArrayCandidate(aux),
               "Auxiliary-textured unlit material must be excluded");

        auto untextured = validUnlit;
        untextured.baseColor = scene::kNoTexture;
        expect(!scene_adopt::isOpaqueUnlitTexturedDomainArrayCandidate(untextured),
               "Untextured OpaqueUnlit must be excluded from TexturedUnlit domain array");
    }

    // 2. Scene-level planner checks: separate CorePbr & OpaqueUnlitTextured 2D_ARRAY groups.
    scene::Scene s{};
    s.meshes.push_back(makeQuadMesh(0.0f));
    s.textures.push_back(makeRgba8Texture(64u, 64u, 0x11u));  // 0: unlit A (64x64)
    s.textures.push_back(makeRgba8Texture(64u, 64u, 0x22u));  // 1: unlit B (64x64)
    s.textures.push_back(makeRgba8Texture(32u, 32u, 0x33u));  // 2: mismatched extent (32x32)
    s.textures.push_back(makeRgba8Texture(64u, 64u, 0x44u));  // 3: core A (64x64)
    s.textures.push_back(makeRgba8Texture(64u, 64u, 0x55u));  // 4: core B (64x64)
    s.textures.push_back(makeRgba8Texture(64u, 64u, 0x66u));  // 5: emissive/aux tex

    auto makeMat = [](bool unlit, scene::TextureIndex albedo) {
        scene::MaterialDef m{};
        m.unlit = unlit;
        m.alphaMode = scene::AlphaMode::Opaque;
        m.baseColor = albedo;
        return m;
    };
    // 0, 1: compatible OpaqueUnlitTextured static materials (must share one unlit 2D_ARRAY group)
    s.materials.push_back(makeMat(true, 0));
    s.materials.push_back(makeMat(true, 1));
    // 2: incompatible extent OpaqueUnlitTextured
    s.materials.push_back(makeMat(true, 2));
    // 3: analyticUnlitGuides
    {
        auto guide = makeMat(true, 0);
        guide.analyticUnlitGuides = true;
        s.materials.push_back(guide);
    }
    // 4: alpha-masked unlit
    {
        auto masked = makeMat(true, 0);
        masked.alphaMode = scene::AlphaMode::Mask;
        s.materials.push_back(masked);
    }
    // 5: auxiliary-textured unlit
    {
        auto aux = makeMat(true, 0);
        aux.emissive = 5;
        s.materials.push_back(aux);
    }
    // 6, 7: compatible CorePbr static materials (must form a separate lit 2D_ARRAY group)
    s.materials.push_back(makeMat(false, 3));
    s.materials.push_back(makeMat(false, 4));

    for (std::uint32_t m = 0; m < s.materials.size(); ++m) {
        scene::SceneObject obj{};
        obj.mesh = 0;
        obj.material = static_cast<scene::MaterialIndex>(m);
        obj.transform[3][0] = static_cast<float>(m) * 2.0f;
        s.objects.push_back(obj);
    }

    scene_adopt::TextureAdoptionLimits limits{};
    limits.maxDimension = 2048u;
    const auto planBoth = scene_adopt::buildDomainTextureArrayPlan(
        s, ctx, QualityTier::Mobile, limits, true, true);
    expect(planBoth.active() && planBoth.groups.size() == 2u,
           "Planner must create two separate groups: one CorePbr and one OpaqueUnlitTextured");

    const std::uint32_t unlitGroup = planBoth.materialToGroup[0];
    const std::uint32_t coreGroup = planBoth.materialToGroup[6];
    expect(unlitGroup != scene_adopt::DomainArrayCoalescingPlan::kNotCoalesced &&
               planBoth.materialToGroup[1] == unlitGroup &&
               planBoth.materialToSlice[0] == 0u &&
               planBoth.materialToSlice[1] == 1u,
           "Compatible OpaqueUnlitTextured materials 0 and 1 must share one domain array group");
    expect(coreGroup != scene_adopt::DomainArrayCoalescingPlan::kNotCoalesced &&
               planBoth.materialToGroup[7] == coreGroup &&
               unlitGroup != coreGroup,
           "CorePbr domain array group must remain strictly separate from OpaqueUnlitTextured");
    expect(planBoth.materialToGroup[2] == scene_adopt::DomainArrayCoalescingPlan::kNotCoalesced &&
               planBoth.materialToGroup[3] == scene_adopt::DomainArrayCoalescingPlan::kNotCoalesced &&
               planBoth.materialToGroup[4] == scene_adopt::DomainArrayCoalescingPlan::kNotCoalesced &&
               planBoth.materialToGroup[5] == scene_adopt::DomainArrayCoalescingPlan::kNotCoalesced,
           "Mismatched-extent, analyticUnlitGuides, alpha-masked, and aux-textured unlit materials must stay excluded");

    const auto& gUnlit = planBoth.groups[unlitGroup];
    expect(gUnlit.albedoArrayOwner != nullptr &&
               gUnlit.albedoArrayOwner->arrayLayers() == 2u &&
               gUnlit.normalArrayOwner == nullptr &&
               gUnlit.mraoArrayOwner == nullptr,
           "Unlit domain array group must own a 2-layer albedo 2D_ARRAY without normal/mrao arrays");

    const auto planCoreOnly = scene_adopt::buildDomainTextureArrayPlan(
        s, ctx, QualityTier::Mobile, limits, true, false);
    expect(planCoreOnly.groups.size() == 1u &&
               planCoreOnly.materialToGroup[0] == scene_adopt::DomainArrayCoalescingPlan::kNotCoalesced &&
               planCoreOnly.materialToGroup[6] != scene_adopt::DomainArrayCoalescingPlan::kNotCoalesced,
           "Disabling unlit domain arrays must still keep CorePbr domain array coalescing active");

    // 3. MaterialLibrary domain array material creation & DigitalPanel isolation.
    vk::DescriptorAllocator descAlloc(ctx, 32u, {
        VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 32u},
        VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 512u},
    });
    MaterialLibraryConfig matCfg{};
    matCfg.maxMaterials = 32u;
    matCfg.materialSetLayout = materialSetLayout;
    matCfg.framesInFlight = 1u;
    matCfg.texturedUnlitEnabled = true;
    matCfg.digitalPanelsEnabled = true;
    MaterialLibrary matLib(&ctx, &descAlloc, matCfg);

    auto tex2d = make2DTexture(ctx, 16u, 16u, VK_FORMAT_R8G8B8A8_SRGB);
    auto arr2d = make2DArrayTexture(ctx, 16u, 16u, 2u, VK_FORMAT_R8G8B8A8_SRGB);

    pbr::Material u0{};
    u0.unlit = true;
    u0.baseColorFactor = {0.9f, 0.8f, 0.7f, 1.0f};
    pbr::Material u1{};
    u1.unlit = true;
    u1.emissiveFactor = {0.2f, 0.9f, 0.4f};
    u1.emissiveStrength = 2.0f;

    std::array<DomainMaterialSliceInput, 2> unlitSlices{{
        DomainMaterialSliceInput{.material = u0, .textures = MaterialTextureInputs{.albedo = tex2d.get()}, .albedoLayer = 0u},
        DomainMaterialSliceInput{.material = u1, .textures = MaterialTextureInputs{.albedo = tex2d.get()}, .albedoLayer = 1u},
    }};
    const MaterialHandle unlitArrMat =
        matLib.createDomainArrayMaterial(unlitSlices, false, arr2d, nullptr, nullptr);
    const auto& entry = matLib.getForDraw(unlitArrMat, 0u);
    expect(entry.isDomainArray &&
               entry.executionClass == MaterialExecutionClass::OpaqueUnlitTextured &&
               entry.domainArrayUbo != nullptr &&
               entry.domainArrayUbo->slices[0].waterScatter.x == 0.0f &&
               entry.domainArrayUbo->slices[1].waterScatter.x == 1.0f,
           "MaterialLibrary must create OpaqueUnlitTextured domain array material with per-slice albedo layers");

    // Verify DrawQueue digital-panel isolation (never enters domain array or affine64).
    Drawable::Item panelItem{};
    panelItem.executionClass = MaterialExecutionClass::DigitalPanel;
    panelItem.featureFlags = pbr::kFeatureFlagNoShadows;
    panelItem.renderMode = pbr::RenderMode::Full;
    expect(DrawQueue::digitalPanelDrawSupported(panelItem),
           "Valid non-array DigitalPanel item must stay supported on dedicated panel bucket");
    panelItem.domainArrayMaterial = true;
    expect(!DrawQueue::digitalPanelDrawSupported(panelItem),
           "DigitalPanel draw must exclude domainArrayMaterial");
}

void verifyRoutingCoalescingAndPipelines(vk::Context& ctx,
                                         VkDescriptorSetLayout viewSetLayout,
                                         VkDescriptorSetLayout materialSetLayout) {
    // 1. DrawQueue execution class routing.
    DrawQueue::Item domainRigid32Affine{};
    domainRigid32Affine.executionClass = MaterialExecutionClass::OpaqueUnlitTextured;
    domainRigid32Affine.domainArrayMaterial = true;
    domainRigid32Affine.affine64Instance = true;
    domainRigid32Affine.rigid32Vertex = true;
    domainRigid32Affine.renderMode = pbr::RenderMode::Full;
    expect(DrawQueue::opaqueExecutionClass(domainRigid32Affine) ==
               MaterialExecutionClass::OpaqueUnlitTextured,
           "DrawQueue must admit OpaqueUnlitTextured for domain-array Rigid32+Affine64 draws");

    DrawQueue::Item domainNonAffine = domainRigid32Affine;
    domainNonAffine.affine64Instance = false;
    expect(DrawQueue::opaqueExecutionClass(domainNonAffine) == MaterialExecutionClass::CorePbr,
           "DrawQueue must reject domainArray OpaqueUnlitTextured without Affine64");

    DrawQueue::Item untexturedUnlitDomain = domainRigid32Affine;
    untexturedUnlitDomain.executionClass = MaterialExecutionClass::OpaqueUnlit;
    expect(DrawQueue::opaqueExecutionClass(untexturedUnlitDomain) == MaterialExecutionClass::CorePbr,
           "DrawQueue must reject domainArray on untextured OpaqueUnlit");

    // 2. MeshPass pipeline selection (when compiled .spv shaders are present in CWD).
    const char* domainFragSpv = "shaders/mesh_opaque_unlit_textured.frag.MGFX_MESH_DOMAIN_ARRAY_1.spv";
    if (std::filesystem::exists("shaders/mesh_opaque_unlit_textured.frag.spv")) {
        expect(std::filesystem::exists(domainFragSpv),
               "Compiled MGFX_MESH_DOMAIN_ARRAY=1 fragment SPIR-V missing alongside mesh_opaque_unlit_textured.frag.spv");

        MeshPassConfig cfg{};
        cfg.hdrFormat = VK_FORMAT_R8G8B8A8_SRGB;
        cfg.depthFormat = VK_FORMAT_D32_SFLOAT;
        cfg.sampleCount = VK_SAMPLE_COUNT_1_BIT;
        cfg.viewSetLayout = viewSetLayout;
        cfg.materialSetLayout = materialSetLayout;
        cfg.writeNormalGBufferConstraint = false;
        cfg.directOutput = true;
        cfg.texturedUnlitMaterials = true;
        cfg.rigid32VerticesEnabled = true;

        MeshPass pass(&ctx, cfg);
        expect(pass.texturedUnlitArrayDirectPipelinesAvailable(),
               "MeshPass must report texturedUnlitArrayDirectPipelinesAvailable() when enabled");

        FrameRenderPlan plan{};
        for (bool rigid32 : {false, true}) {
            for (bool ds : {false, true}) {
                const vk::Pipeline* p = pass.meshPipelineFor(
                    MeshPass::MeshSurfacePass::Opaque, ds, plan, false,
                    MaterialExecutionClass::OpaqueUnlitTextured, false,
                    rigid32, true, true);
                const vk::Pipeline* nonArrayP = pass.meshPipelineFor(
                    MeshPass::MeshSurfacePass::Opaque, ds, plan, false,
                    MaterialExecutionClass::OpaqueUnlitTextured, false,
                    rigid32, true, false);
                expect(p != nullptr && p != nonArrayP,
                       "MeshPass must select dedicated domain-array textured-unlit Affine64 pipeline");
            }
        }
    }

    // 3. FrameDrawIndex + MeshDrawCoalescing single-indirect-span verification.
    const auto meshData = makeQuadMesh(0.0f);
    vk::Mesh rigidMesh(ctx,
                       meshData.vertices.data(), meshData.vertices.size(),
                       meshData.indices.data(), meshData.indices.size(),
                       vk::MeshVertexFormat::Rigid32, true);
    vk::Buffer instBuf(ctx, sizeof(vk::StaticAffineInstance64) * 4u,
                       VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                       vk::BufferLocation::HostVisible);

    auto makeCoalescedItem = [&](std::uint32_t firstIndex,
                                 std::uint32_t firstInstance,
                                 float zDist) {
        Drawable::Item it{};
        it.mesh = &rigidMesh;
        it.instanceBuf = instBuf.handle();
        it.instanceOffset = 0u;
        it.material = 100u;
        it.executionClass = MaterialExecutionClass::OpaqueUnlitTextured;
        it.domainArrayMaterial = true;
        it.affine64Instance = true;
        it.rigid32Vertex = true;
        it.firstIndex = firstIndex;
        it.indexCount = 36u;
        it.firstInstance = firstInstance;
        it.instanceCount = 1u;
        it.multiDrawPacketEligible = true;
        it.worldBoundsValid = true;
        it.worldBounds = {math::vec3(0.0f, 0.0f, -zDist), 1.0f};
        it.bounds = it.worldBounds;
        return it;
    };

    // Place items at varied coarse bands (3m, 12m, 30m) + an unrelated item in between.
    Drawable::Item otherMat = makeCoalescedItem(900u, 90u, 8.0f);
    otherMat.material = 200u;
    otherMat.domainArrayMaterial = false;
    otherMat.affine64Instance = false;
    otherMat.rigid32Vertex = false;

    std::vector<Drawable::Item> items{
        makeCoalescedItem(0u, 0u, 30.0f),
        otherMat,
        makeCoalescedItem(36u, 1u, 3.0f),
        makeCoalescedItem(72u, 2u, 12.0f),
    };

    FrameDrawIndex index(16u, 16u, true, true);
    index.rebuild(items, 16u, math::vec3(0.0f));
    const auto bucketIndices = index.opaqueIndices(
        OpaqueDrawPhase::Early, FrameDrawIndex::OpaqueBucket::TexturedUnlitSingleFull);
    expect(bucketIndices.size() == 4u,
           "All 4 TexturedUnlit items must land in TexturedUnlitSingleFull");

    // Locate the 3 domain-array items (materials=100, indices 0, 2, 3) and assert
    // they form one contiguous multi-draw-indirect packet without fragmenting across depths.
    std::vector<std::uint32_t> coalescedPos;
    for (std::uint32_t pos = 0; pos < bucketIndices.size(); ++pos) {
        if (items[bucketIndices[pos]].material == 100u) {
            coalescedPos.push_back(pos);
        }
    }
    expect(coalescedPos.size() == 3u &&
               coalescedPos[1] == coalescedPos[0] + 1u &&
               coalescedPos[2] == coalescedPos[1] + 1u,
           "Domain-array OpaqueUnlitTextured items must stay 100% contiguous across coarse depth bands");
    for (std::size_t k = 0; k + 1u < coalescedPos.size(); ++k) {
        const auto& a = items[bucketIndices[coalescedPos[k]]];
        const auto& b = items[bucketIndices[coalescedPos[k + 1u]]];
        expect(detail::canShareOpaqueIndirectPacket(a, b),
               "Contiguous domain-array Rigid32+Affine64 items must coalesce into one vkCmdDrawIndexedIndirect span");
    }
}

void verifyEarlyZBucketOrderAndCoarseDepthBands(vk::Context& ctx) {
    using Index = FrameDrawIndex;
    using Bucket = Index::OpaqueBucket;

    // 1. CorePbr & ExtendedPbr must precede OpaqueUnlitTextured & OpaqueUnlit.
    const auto order = Index::opaqueBucketOrder();
    auto posOf = [&](Bucket target) {
        return std::distance(order.begin(), std::find(order.begin(), order.end(), target));
    };
    for (Bucket fg : {Bucket::CoreSingleFull, Bucket::CoreDoubleFull,
                      Bucket::CoreSingleCompact, Bucket::CoreDoubleCompact,
                      Bucket::ExtendedSingleFull, Bucket::ExtendedDoubleFull,
                      Bucket::ExtendedSingleCompact, Bucket::ExtendedDoubleCompact}) {
        for (Bucket bg : {Bucket::TexturedUnlitSingleFull, Bucket::TexturedUnlitDoubleFull,
                          Bucket::UnlitSingleFull, Bucket::UnlitDoubleFull}) {
            expect(posOf(fg) < posOf(bg),
                   "Foreground CorePbr/ExtendedPbr buckets must precede OpaqueUnlit* backdrop buckets");
        }
    }

    // 2. 4 coarse depth bands: <6m, 6..18m, 18..45m, >45m.
    expect(Index::quantizeCoarseDepthBand(1.5f) == 0u &&
               Index::quantizeCoarseDepthBand(5.99f) == 0u &&
               Index::quantizeCoarseDepthBand(6.0f) == 1u &&
               Index::quantizeCoarseDepthBand(17.99f) == 1u &&
               Index::quantizeCoarseDepthBand(18.0f) == 2u &&
               Index::quantizeCoarseDepthBand(44.99f) == 2u &&
               Index::quantizeCoarseDepthBand(45.0f) == 3u &&
               Index::quantizeCoarseDepthBand(250.0f) == 3u,
           "quantizeCoarseDepthBand must partition distances into 4 bands (<6, 6..18, 18..45, >45)");

    // 3. Distinct materials sort front-to-back across all 4 coarse bands, while a
    //    multi-item same-material indirect run stays contiguous.
    const auto meshData = makeQuadMesh(0.0f);
    vk::Mesh coreMesh(ctx,
                      meshData.vertices.data(), meshData.vertices.size(),
                      meshData.indices.data(), meshData.indices.size(),
                      vk::MeshVertexFormat::Canonical, true);
    auto makeCoreItem = [&](MaterialHandle mat, float centerZ) {
        Drawable::Item it{};
        it.mesh = &coreMesh;
        it.material = mat;
        it.executionClass = MaterialExecutionClass::CorePbr;
        it.multiDrawPacketEligible = true;
        it.worldBoundsValid = true;
        it.worldBounds = {math::vec3(0.0f, 0.0f, -centerZ), 1.0f};
        it.bounds = it.worldBounds;
        return it;
    };

    // Band 3 (nearest=50m), Band 1 (nearest=10m), Band 2 run member A (nearest=30m),
    // Band 0 (nearest=3m), Band 2 run member B (same material=30, nearest=35m).
    std::vector<Drawable::Item> items{
        makeCoreItem(40u, 51.0f),  // 0 -> band 3 (>45m)
        makeCoreItem(20u, 11.0f),  // 1 -> band 1 (6..18m)
        makeCoreItem(30u, 31.0f),  // 2 -> band 2 run (mat 30)
        makeCoreItem(10u, 4.0f),   // 3 -> band 0 (<6m)
        makeCoreItem(30u, 36.0f),  // 4 -> band 2 run (mat 30, must stay adjacent to 2!)
    };

    Index index(16u, 16u);
    index.rebuild(items, 16u, math::vec3(0.0f));
    const auto early = index.opaqueIndices(OpaqueDrawPhase::Early, Bucket::CoreSingleFull);
    expect(early.size() == 5u &&
               early[0] == 3u &&  // <6m
               early[1] == 1u &&  // 6..18m
               early[2] == 2u && early[3] == 4u &&  // 18..45m contiguous run
               early[4] == 0u,    // >45m
           "Distinct materials must sort across 4 coarse front-to-back bands without splitting same-material runs");
}

}  // namespace

int main() {
    try {
        verifyAbiSizes();

        vk::Context::CreateInfo ci{};
        ci.appName = "UnlitDomainArrayEarlyZContract";
        ci.nativeSurfaceMode = vk::NativeSurfaceMode::None;
        vk::Context ctx(ci);

        verifyEarlyZBucketOrderAndCoarseDepthBands(ctx);

        ViewOrchestrator viewOwner(&ctx);
        viewOwner.initialize();

        auto builder = vk::DescriptorSetLayoutBuilder().addBinding(
            pbr::kMaterialScalarsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
        for (const auto& slot : pbr::kMaterialTextureSlots) {
            if (slot.state == pbr::MaterialTextureSlotState::Implemented) {
                builder.addBinding(
                    slot.binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
            }
        }
        ScopedDescriptorLayout materialLayout{
            ctx.device().logical(), builder.build(ctx.device().logical())};

        verifyDomainPlannerAndMaterialClassification(ctx, materialLayout.handle);
        verifyRoutingCoalescingAndPipelines(ctx, viewOwner.layout(), materialLayout.handle);

        std::cout << "unlit_domain_array_earlyz_contract: OK\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
