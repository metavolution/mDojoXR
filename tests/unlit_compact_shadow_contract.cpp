// Wave C (Option C2) contract:
//   1. StaticBatchZoner + SceneOptimizationPolicy::compactDirectDefault() pack
//      ordinary & textured unlit geometry into Rigid32 vertices + Affine64
//      static instances while preserving full layouts for analyticUnlitGuides.
//   2. DrawQueue & DirectForward MeshPass build and select dedicated unlit
//      Rigid32, Affine64, and CompactInstanceData pipelines (closing CorePbr
//      fallbacks) and accept shadowCascadeCount == 1 single-cascade
//      specialization.
//   3. ShadowPassConfig defaults rigid32ShadowsEnabled = true, and ShadowPass
//      cascade ortho fitting produces strictly rotation-invariant texel sizes,
//      texel-snapped world origins, and full stereo frustum containment under
//      arbitrary 3D head rotations.

#include "MeshPass.h"
#include "ShadowPass.h"
#include "scene_adopt/AdoptionJobWindow.h"
#include "scene_adopt/StaticBatchZoner.h"
#include "mgfx/DrawQueue.h"
#include "mgfx/FrameRenderPlan.h"
#include "mgfx/FrameViews.h"
#include "mgfx/MaterialLibrary.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/ShadowPassConfig.h"
#include "mgfx/ViewOrchestrator.h"
#include "mgfx/core/TaskGraph.h"
#include "mgfx/math/Projection.h"
#include "mgfx/pbr/Light.h"
#include "mgfx/pbr/MaterialPack.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/scene/SceneOptimizationPolicy.h"
#include "mgfx/vk/AsyncUploader.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Mesh.h"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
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

scene::MeshData makeTriangleMesh(float zOffset) {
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
        v.joints = {0, 0, 0, 0};
        v.weights = {0.0f, 0.0f, 0.0f, 0.0f};
    }
    return mesh;
}

void verifyUnlitStaticBatching(vk::Context& ctx) {
    scene::Scene source{};
    source.meshes.push_back(makeTriangleMesh(0.0f));
    source.meshes.push_back(makeTriangleMesh(1.0f));
    source.meshes.push_back(makeTriangleMesh(2.0f));

    // Material 0: untextured opaque unlit -> Rigid32 + Affine64.
    scene::MaterialDef unlitPlain{};
    unlitPlain.unlit = true;
    unlitPlain.baseColor = scene::kNoTexture;
    unlitPlain.alphaMode = scene::AlphaMode::Opaque;

    // Material 1: textured opaque unlit -> Rigid32 + Affine64.
    scene::MaterialDef unlitTextured{};
    unlitTextured.unlit = true;
    unlitTextured.baseColor = 0;
    unlitTextured.alphaMode = scene::AlphaMode::Opaque;

    // Material 2: analytic unlit guide -> Standard (Vertex96) + non-Affine64.
    scene::MaterialDef unlitGuide{};
    unlitGuide.unlit = true;
    unlitGuide.analyticUnlitGuides = true;
    unlitGuide.alphaMode = scene::AlphaMode::Opaque;

    source.materials = {unlitPlain, unlitTextured, unlitGuide};

    for (std::uint32_t i = 0; i < 3; ++i) {
        scene::SceneObject obj{};
        obj.mesh = i;
        obj.material = i;
        obj.transform = glm::translate(
            math::mat4(1.0f), math::vec3(static_cast<float>(i) * 4.0f, 0.0f, 0.0f));
        obj.baseColorTint = {0.9f, 0.8f, 0.7f, 1.0f};
        source.objects.push_back(obj);
    }

    const auto policy = scene::SceneOptimizationPolicy::compactDirectDefault();
    expect(policy.preferCompactRigidVertices,
           "compactDirectDefault must prefer Rigid32 vertices");

    core::TaskGraph taskGraph(2);
    vk::AsyncUploader uploader(ctx);
    scene::SceneHandle handle{};
    handle.materials = {10, 11, 12};

    scene_adopt::AdoptionJobWindow jobs{8, 1024 * 1024, 4 * 1024 * 1024};
    std::exception_ptr adoptionError;
    try {
        scene_adopt::prepareCandidateMeshes(
            source, ctx, taskGraph, uploader, handle, jobs,
            policy.preferCompactRigidVertices);
        taskGraph.waitAll();
        jobs.drain();
        scene_adopt::buildObjectsAndStaticBatches(
            source, ctx, taskGraph, uploader, false, 16, handle, jobs, true, nullptr);
    } catch (...) {
        adoptionError = std::current_exception();
    }
    taskGraph.waitAll();
    jobs.drain();
    if (!adoptionError) {
        adoptionError = jobs.failure();
    }
    uploader.flushAndWait();
    if (adoptionError) {
        std::rethrow_exception(adoptionError);
    }

    expect(handle.meshes.size() == 3, "expected 3 adopted meshes");
    expect(handle.meshes[0] && handle.meshes[0]->vertexFormat() == vk::MeshVertexFormat::Rigid32,
           "untextured mat.unlit mesh was not packed as Rigid32");
    expect(handle.meshes[1] && handle.meshes[1]->vertexFormat() == vk::MeshVertexFormat::Rigid32,
           "textured mat.unlit mesh was not packed as Rigid32");
    expect(handle.meshes[2] && handle.meshes[2]->vertexFormat() == vk::MeshVertexFormat::Canonical,
           "analyticUnlitGuides mesh must remain Canonical Vertex96");

    std::array<bool, 3> sawMaterialBatch{false, false, false};
    for (const auto& batch : handle.staticOpaqueBatches) {
        expect(batch.materialIndex < 3, "unexpected material index in static batch");
        sawMaterialBatch[batch.materialIndex] = true;
        if (batch.materialIndex == 0 || batch.materialIndex == 1) {
            expect(batch.affine64,
                   "ordinary/textured unlit static batch must use Affine64");
        } else {
            expect(!batch.affine64,
                   "analyticUnlitGuides static batch must stay off Affine64");
        }
    }
    expect(sawMaterialBatch[0] && sawMaterialBatch[1] && sawMaterialBatch[2],
           "missing expected static batch for one of the test materials");
}

void verifyDrawQueueAndDirectMeshPass(vk::Context& ctx,
                                      VkDescriptorSetLayout viewLayout,
                                      VkDescriptorSetLayout materialLayout) {
    // 1. DrawQueue classification checks across Rigid32, Affine64, Compact & Wind flags.
    for (auto cls : {MaterialExecutionClass::OpaqueUnlit,
                     MaterialExecutionClass::OpaqueUnlitTextured}) {
        Drawable::Item item{};
        item.executionClass = cls;
        item.rigid32Vertex = true;
        item.affine64Instance = true;
        item.featureFlags = pbr::kFeatureFlagNoShadows |
                            pbr::kFeatureFlagAlwaysRender |
                            pbr::kFeatureFlagGroupOrthoUniform |
                            pbr::kFeatureFlagGroupIdentity |
                            pbr::kFeatureFlagEmissiveScale;
        expect(DrawQueue::opaqueExecutionClass(item) == cls,
               "DrawQueue dropped unlit class on Rigid32/Affine64/GroupIdentity/EmissiveScale");

        Drawable::Item compactItem{};
        compactItem.executionClass = cls;
        compactItem.isCompact = true;
        compactItem.featureFlags = pbr::kFeatureFlagWindSway |
                                   pbr::kFeatureFlagWindGust |
                                   pbr::kFeatureFlagEpiSculptKinetic |
                                   pbr::kFeatureFlagCompactKinetic |
                                   pbr::kFeatureFlagGroupIdentity |
                                   pbr::kFeatureFlagEmissiveScale;
        expect(DrawQueue::opaqueExecutionClass(compactItem) == cls,
               "DrawQueue dropped unlit class on CompactInstanceData/WindBatch");

        Drawable::Item skinned = item;
        skinned.hasSkinning = true;
        expect(DrawQueue::opaqueExecutionClass(skinned) == MaterialExecutionClass::CorePbr,
               "skinned item must fall back to CorePbr");
    }

    // 2. DirectForward MeshPass construction with shadowCascadeCount == 1 & 3.
    const auto& dev = ctx.device();
    constexpr VkFormat colorFormat = VK_FORMAT_R8G8B8A8_SRGB;
    constexpr VkFormat replacementColor = VK_FORMAT_B8G8R8A8_SRGB;
    constexpr VkFormat depthFormat = VK_FORMAT_D32_SFLOAT;
    constexpr VkExtent2D extent{32, 32};
    const auto samples = dev.attachmentSampleCounts(
        colorFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, extent);
    expect((samples & VK_SAMPLE_COUNT_1_BIT) != 0,
           "device must support 1x R8G8B8A8_SRGB");

    for (std::uint32_t cascadeCount : {1u, 3u}) {
        const auto plan = resolvePresentationPipelinePlan(
            {.path = PresentationPath::DirectForward, .samples = 1},
            VK_FORMAT_UNDEFINED, colorFormat, depthFormat);

        MeshPassConfig cfg{};
        cfg.hdrFormat = plan.scene.colorFormat;
        cfg.depthFormat = plan.scene.depthFormat;
        cfg.viewSetLayout = viewLayout;
        cfg.materialSetLayout = materialLayout;
        cfg.translucentEnabled = true;
        cfg.writeNormalGBufferConstraint = false;
        cfg.sampleCount = plan.scene.samples;
        cfg.directOutput = plan.directOutput;
        cfg.inlineUnlitMaterials = true;
        cfg.texturedUnlitMaterials = true;
        cfg.analyticUnlitGuides = true;
        cfg.rigid32VerticesEnabled = true;
        cfg.compactInstancePipelines = true;
        cfg.shadowCascadeCount = cascadeCount;

        MeshPass mesh(&ctx, cfg);
        expect(mesh.opaqueUnlitPipelinesAvailable(),
               "DirectForward MeshPass did not build OpaqueUnlit pipelines");
        expect(mesh.texturedUnlitPipelinesAvailable(),
               "DirectForward MeshPass did not build OpaqueUnlitTextured pipelines");
        expect(mesh.translucentUnlitPipelinesAvailable(),
               "DirectForward MeshPass did not build TranslucentUnlit pipelines");

        FrameRenderPlan framePlan{};
        for (bool doubleSided : {false, true}) {
            const auto* stdCore = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                false, MaterialExecutionClass::CorePbr, false, false, false);
            const auto* stdUnlit = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                false, MaterialExecutionClass::OpaqueUnlit, false, false, false);
            const auto* stdTex = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                false, MaterialExecutionClass::OpaqueUnlitTextured, false, false, false);

            const auto* r32Core = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                false, MaterialExecutionClass::CorePbr, false, true, false);
            const auto* r32Unlit = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                false, MaterialExecutionClass::OpaqueUnlit, false, true, false);
            const auto* r32Tex = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                false, MaterialExecutionClass::OpaqueUnlitTextured, false, true, false);

            const auto* a64Core = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                false, MaterialExecutionClass::CorePbr, false, false, true);
            const auto* a64Unlit = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                false, MaterialExecutionClass::OpaqueUnlit, false, false, true);
            const auto* a64Tex = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                false, MaterialExecutionClass::OpaqueUnlitTextured, false, false, true);

            const auto* r32a64Core = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                false, MaterialExecutionClass::CorePbr, false, true, true);
            const auto* r32a64Unlit = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                false, MaterialExecutionClass::OpaqueUnlit, false, true, true);
            const auto* r32a64Tex = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                false, MaterialExecutionClass::OpaqueUnlitTextured, false, true, true);

            const auto* cmpCore = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                true, MaterialExecutionClass::CorePbr, false, false, false);
            const auto* cmpUnlit = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                true, MaterialExecutionClass::OpaqueUnlit, false, false, false);
            const auto* cmpTex = mesh.meshPipelineFor(
                MeshPass::MeshSurfacePass::Opaque, doubleSided, framePlan,
                true, MaterialExecutionClass::OpaqueUnlitTextured, false, false, false);

            const std::array<const vk::Pipeline*, 15> all{
                stdCore, stdUnlit, stdTex,
                r32Core, r32Unlit, r32Tex,
                a64Core, a64Unlit, a64Tex,
                r32a64Core, r32a64Unlit, r32a64Tex,
                cmpCore, cmpUnlit, cmpTex};
            for (const auto* p : all) {
                expect(p != nullptr && p->handle() != VK_NULL_HANDLE,
                       "missing DirectForward unlit or core pipeline permutation");
                expect(p->layout() == mesh.sharedPipelineLayout(),
                       "pipeline layout mismatch");
            }
            for (std::size_t i = 0; i < all.size(); ++i) {
                for (std::size_t j = i + 1; j < all.size(); ++j) {
                    expect(all[i]->handle() != all[j]->handle(),
                           "unlit specialization collided with another pipeline family");
                }
            }
        }

        // Format refresh must retain single-cascade and unlit specialization pipelines.
        if (dev.attachmentSampleCounts(
                replacementColor, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, extent) &
            VK_SAMPLE_COUNT_1_BIT) {
            expect(mesh.preparePipelineFormats(replacementColor, depthFormat),
                   "format preparation failed");
            mesh.commitPreparedPipelineFormats();
            expect(mesh.meshPipelineFor(
                       MeshPass::MeshSurfacePass::Opaque, false, framePlan,
                       true, MaterialExecutionClass::OpaqueUnlitTextured) != nullptr,
                   "compact textured unlit lost across format refresh");
        }
    }
}

void verifyShadowRigid32AndRotationInvariance(vk::Context& ctx,
                                              VkDescriptorSetLayout viewLayout,
                                              VkDescriptorSetLayout materialLayout) {
    ShadowPassConfig cfg{};
    expect(cfg.rigid32ShadowsEnabled,
           "ShadowPassConfig::rigid32ShadowsEnabled must default to true");
    cfg.framesInFlight = 1;
    cfg.shadowMapSize = 1024;
    cfg.shadowZNear = 0.05f;
    cfg.shadowZFar = 45.0f;

    ShadowPass shadow(&ctx, cfg);
    shadow.initialize(viewLayout, materialLayout);

    pbr::LightsBlock lights{};
    lights.activeCount = 1;
    lights.lights[0].positionKind = math::vec4(
        glm::normalize(math::vec3(0.42f, -0.85f, 0.31f)), 0.0f);
    lights.lights[0].colorRadiance = math::vec4(1.0f, 0.98f, 0.95f, 3.0f);

    const float zNear = 0.05f;
    const float zFar = 45.0f;
    const std::array<math::mat4, 2> eyeProj{
        math::perspectiveVkOffCenter(-0.85f, 0.72f, 0.80f, -0.82f, zNear, zFar),
        math::perspectiveVkOffCenter(-0.72f, 0.85f, 0.80f, -0.82f, zNear, zFar),
    };
    const std::array<math::vec3, 2> localEyeOffsets{
        math::vec3(-0.032f, 0.0f, 0.0f),
        math::vec3(+0.032f, 0.0f, 0.0f),
    };

    const math::vec3 pivot(1.37f, 1.65f, -2.19f);
    struct EulerPose { float yawDeg; float pitchDeg; float rollDeg; };
    const std::array<EulerPose, 10> poses{{
        {  0.0f,   0.0f,   0.0f},
        { 17.5f,   0.0f,   0.0f},
        { 45.0f,   0.0f,   0.0f},
        {132.0f,   0.0f,   0.0f},
        {-73.0f,  28.0f,   0.0f},
        { 22.0f, -42.0f,  15.0f},
        {-115.f,  58.0f, -24.0f},
        {179.0f, -64.0f,  31.0f},
        {  0.3f,   0.2f,  -0.4f},
        { 90.0f,  72.0f,  18.0f},
    }};

    std::array<float, pbr::kNumShadowCascades> baselineHalfSpan{};
    bool hasBaseline = false;

    for (const auto& pose : poses) {
        math::mat4 rot(1.0f);
        rot = glm::rotate(rot, glm::radians(pose.yawDeg), math::vec3(0.0f, 1.0f, 0.0f));
        rot = glm::rotate(rot, glm::radians(pose.pitchDeg), math::vec3(1.0f, 0.0f, 0.0f));
        rot = glm::rotate(rot, glm::radians(pose.rollDeg), math::vec3(0.0f, 0.0f, 1.0f));
        const math::mat3 rot3(rot);

        FrameViews frameViews{};
        frameViews.layout = PresentationLayout::XR;
        frameViews.count = 2;
        for (std::uint32_t eye = 0; eye < 2; ++eye) {
            auto& fv = frameViews.views[eye];
            fv.eye = pivot + rot3 * localEyeOffsets[eye];
            const math::mat4 worldFromCam =
                glm::translate(math::mat4(1.0f), fv.eye) * rot;
            fv.view = glm::inverse(worldFromCam);
            fv.unjitteredProjection = eyeProj[eye];
            fv.projection = eyeProj[eye];
            fv.viewProjection = fv.projection * fv.view;
            fv.inverseViewProjection = glm::inverse(fv.viewProjection);
            fv.sceneExtent = {1680, 1760};
            fv.outputExtent = {1680, 1760};
            fv.nearPlane = zNear;
            fv.farPlane = zFar;
        }

        const auto cascadesOpt = shadow.prepareCascadeFrame(&lights, frameViews, 0);
        expect(cascadesOpt.has_value(),
               "ShadowPass::prepareCascadeFrame failed for stereo XR pose");
        const auto& cascades = *cascadesOpt;

        for (std::uint32_t c = 0; c < pbr::kNumShadowCascades; ++c) {
            const math::mat4& m = cascades.matrices[c];
            // orthoVk maps x in [-h, h] to [-1, 1] with scale m[0][0] == 1 / h.
            expect(m[0][0] != 0.0f && std::isfinite(m[0][0]),
                   "invalid cascade projection scale");
            const float halfExtent = 1.0f / std::sqrt(
                m[0][0] * m[0][0] + m[1][0] * m[1][0] + m[2][0] * m[2][0]);
            if (!hasBaseline) {
                baselineHalfSpan[c] = halfExtent;
            } else {
                const float relDiff = std::abs(halfExtent - baselineHalfSpan[c]) /
                                      baselineHalfSpan[c];
                expect(relDiff <= 1e-4f,
                       "shadow cascade texel size drifted under HMD rotation");
            }

            // World origin (0,0,0) must land on an exact integer texel coordinate.
            const math::vec4 originNdc = m * math::vec4(0.0f, 0.0f, 0.0f, 1.0f);
            const float mapSizeF = static_cast<float>(cfg.shadowMapSize);
            const float texelU = 0.5f * (originNdc.x + 1.0f) * mapSizeF;
            const float texelV = 0.5f * (originNdc.y + 1.0f) * mapSizeF;
            expect(std::abs(texelU - std::round(texelU)) < 5e-3f &&
                       std::abs(texelV - std::round(texelV)) < 5e-3f,
                   "world origin projected with sub-texel drift instead of integer texel snap");

            // Every rotated corner of this cascade's stereo frustum slice must stay inside NDC.
            const float sliceNear = (c == 0) ? zNear : cascades.splits[c - 1];
            const float sliceFar = cascades.splits[c];
            for (std::uint32_t eye = 0; eye < 2; ++eye) {
                const math::mat4 invView = glm::inverse(frameViews.views[eye].view);
                const math::mat4& p = frameViews.views[eye].unjitteredProjection;
                for (float ndcX : {-1.0f, 1.0f}) {
                    for (float ndcY : {-1.0f, 1.0f}) {
                        const float vx = (ndcX - p[2][0]) / p[0][0];
                        const float vy = (ndcY - p[2][1]) / p[1][1];
                        for (float depth : {sliceNear, sliceFar}) {
                            const math::vec4 worldCorner =
                                invView * math::vec4(vx * depth, vy * depth, -depth, 1.0f);
                            const math::vec4 shadowClip = m * worldCorner;
                            expect(std::abs(shadowClip.x) <= 1.002f &&
                                       std::abs(shadowClip.y) <= 1.002f &&
                                       shadowClip.z >= -0.002f &&
                                       shadowClip.z <= 1.002f,
                                   "rotated stereo frustum slice corner escaped shadow ortho volume");
                        }
                    }
                }
            }
        }
        hasBaseline = true;
    }
}

} // namespace

int main() {
    try {
        vk::Context::CreateInfo ci{};
        ci.appName = "UnlitCompactShadowContract";
        ci.nativeSurfaceMode = vk::NativeSurfaceMode::None;
        vk::Context ctx(ci);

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

        verifyUnlitStaticBatching(ctx);
        verifyDrawQueueAndDirectMeshPass(ctx, viewOwner.layout(), materialLayout.handle);
        verifyShadowRigid32AndRotationInvariance(
            ctx, viewOwner.layout(), materialLayout.handle);

        std::cout << "unlit_compact_shadow_contract: OK\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
