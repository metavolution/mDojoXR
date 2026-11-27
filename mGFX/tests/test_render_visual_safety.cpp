// Renderer-level regression fence for the desktop salt-and-pepper incident.
// It complements image capture testing with deterministic checks that can run
// on a CI worker without a Vulkan display.  Medium/High are deliberately
// covered because they activate the shadow and environment-IBL paths that
// Basic does not own.

#include "mgfx/RenderQuality.h"
#include "mgfx/PostEffectCatalog.h"
#include "mgfx/EnvironmentIblPolicy.h"
#include "mgfx/FrameDrawIndex.h"
#include "mgfx/SceneOptionalPassPolicy.h"
#include "mgfx/RenderOwnershipDrift.h"
#include "mgfx/ShadowOwnershipPolicy.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/AutoExposureUniformPacker.h"
#include "mgfx/pbr/BloomUniformPacker.h"
#include "mgfx/pbr/CullUniformPacker.h"
#include "mgfx/pbr/HZBUniformPacker.h"
#include "mgfx/pbr/LightCullUniformPacker.h"
#include "mgfx/pbr/MotionBlurUniformPacker.h"
#include "mgfx/pbr/PostProcessUniformPacker.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/pbr/ScreenSpaceRaymarchPacker.h"
#include "mgfx/pbr/ShadowUniformPacker.h"
#include "mgfx/pbr/SkinningUniformPacker.h"
#include "mgfx/pbr/TAAUniformPacker.h"
#include "mgfx/pbr/Tonemap.h"
#include "mgfx/pbr/ViewUniformPacker.h"
#include "mgfx/pbr/VolumetricFogUniformPacker.h"
#include "mgfx/scene/JointMatrixArena.h"
#include "mgfx/vk/Instance.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <string>

namespace {

bool expect(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

std::string loadSource(const char* relativePath) {
    const std::filesystem::path path =
        std::filesystem::path(MGFX_SOURCE_DIR) / relativePath;
    std::ifstream stream(path);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

bool testTierOwnership() {
    bool ok = true;
    const auto basic = mgfx::RenderQuality::basic();
    const auto mobile = mgfx::RenderQuality::mobile();
    const auto standard = mgfx::RenderQuality::standard();
    const auto high = mgfx::RenderQuality::high();
    const auto ultra = mgfx::RenderQuality::ultra();
    const auto basicPlan = mgfx::resolveShadowOwnershipPlan(basic);
    const auto mobilePlan = mgfx::resolveShadowOwnershipPlan(mobile);
    const auto standardPlan = mgfx::resolveShadowOwnershipPlan(standard);
    const auto highPlan = mgfx::resolveShadowOwnershipPlan(high);
    auto forcedBasicAmbient = mgfx::RenderQuality::basic();
    forcedBasicAmbient.atmosphereIBLEnabled = true;
    forcedBasicAmbient.envIBLEnabled = true;
    const auto forcedBasicEnvironment = mgfx::resolveEnvironmentIblPlan(
        forcedBasicAmbient, true);

    ok &= expect(!basicPlan.cascadedShadows && !basicPlan.shadowAtlas,
                 "Basic must never acquire shadow resources");
    ok &= expect(!basic.atmosphereIBLEnabled && !mobile.atmosphereIBLEnabled &&
                     !standard.atmosphereIBLEnabled,
                 "atmosphere/IBL must stay outside normal quality tiers");
    ok &= expect(!forcedBasicEnvironment.allocateRealCubes &&
                     !forcedBasicEnvironment.bootBake &&
                     !forcedBasicEnvironment.tickBake &&
                     !forcedBasicEnvironment.useBakedAmbient,
                 "Basic must fail closed even when raw ambient flags are forced on");
    ok &= expect(mobilePlan.cascadedShadows && !mobilePlan.shadowAtlas,
                 "Mobile must exercise cascades without an atlas");
    ok &= expect(standardPlan.cascadedShadows && standardPlan.shadowAtlas,
                 "Standard must exercise cascades and atlas ownership");
    ok &= expect(highPlan.cascadedShadows && highPlan.shadowAtlas,
                 "High must preserve full shadow ownership");
    ok &= expect(high.atmosphereIBLEnabled && high.envIBLEnabled &&
                     high.shadowMapSize >= standard.shadowMapSize,
                 "High must own atmosphere/IBL and high-resolution shadow paths");
    ok &= expect(ultra.atmosphereIBLEnabled && ultra.envIBLEnabled &&
                     ultra.shadowMapSize >= high.shadowMapSize,
                 "Ultra must retain High's atmosphere/IBL ownership route");
    return ok;
}

bool testFeatureSentinels() {
    bool ok = true;
    ok &= expect(mgfx::pbr::kFeatureFlagNoShadows != 0U,
                 "No-shadow must remain an explicit non-zero feature bit");
    ok &= expect((mgfx::pbr::kFeatureFlagNoShadows &
                  mgfx::pbr::kFeatureFlagRefraction) == 0U,
                 "No-shadow and refraction feature bits must not alias");
    return ok;
}

bool testInstanceRecordAbi() {
    // These are the bytes copied to the mapped instance arena.  A mismatch
    // here is not a cosmetic bug: it makes the GPU fetch a later record at a
    // wrong byte boundary and can turn arbitrary float bits into PBR inputs.
    bool ok = true;
    ok &= expect(sizeof(mgfx::vk::InstanceData) == 112,
                 "regular instance record must remain a 112-byte GPU stride");
    ok &= expect(offsetof(mgfx::vk::InstanceData, model) == 0 &&
                 offsetof(mgfx::vk::InstanceData, baseColorTint) == 64 &&
                 offsetof(mgfx::vk::InstanceData, pbrOverride) == 80 &&
                 offsetof(mgfx::vk::InstanceData, velocity) == 96,
                 "regular instance fields must retain their GPU byte offsets");
    ok &= expect(sizeof(mgfx::vk::CompactInstanceData) == 64,
                 "compact instance record must remain a 64-byte GPU stride");
    ok &= expect(offsetof(mgfx::vk::CompactInstanceData, posRadius) == 0 &&
                 offsetof(mgfx::vk::CompactInstanceData, baseColorTint) == 16 &&
                 offsetof(mgfx::vk::CompactInstanceData, pbrOverride) == 32 &&
                 offsetof(mgfx::vk::CompactInstanceData, velocity) == 48,
                 "compact instance fields must retain their GPU byte offsets");
    return ok;
}

bool testAtmosphereUboSafety() {
    bool ok = true;
    mgfx::pbr::Atmosphere atmosphere{};
    const auto disabled = mgfx::pbr::packAtmosphereBlock(atmosphere, false, true, 5.0f);
    ok &= expect(disabled.horizonTint == mgfx::math::vec4(0.0f) &&
                 disabled.zenithTint == mgfx::math::vec4(0.0f) &&
                 disabled.atmosControl == mgfx::math::vec4(0.0f) &&
                 disabled.groundTint == mgfx::math::vec4(0.0f),
                 "normal tiers must upload a zero atmosphere UBO sentinel");
    const auto engine = loadSource("src/Engine.cpp");
    ok &= expect(engine.find("atmosBufPtrs[i] = m_backgroundAtmosBuffers[i].get()") != std::string::npos &&
                 engine.find(".atmosphereBuffers = std::span<const std::unique_ptr<vk::Buffer>>(m_atmosBuffers)") != std::string::npos,
                 "post and mesh descriptors must retain separate atmosphere buffer ownership");
    const auto background = mgfx::pbr::packBackgroundAtmosphereBlock(atmosphere);
    ok &= expect(background.horizonTint == mgfx::math::vec4(atmosphere.horizonTint, atmosphere.worldRadiance) &&
                 background.groundTint == mgfx::math::vec4(atmosphere.groundTint, 0.0f) &&
                 background.atmosControl.z == 0.0f && background.atmosControl.w == 0.0f,
                 "post background must retain authored palette without admitting baked IBL");
    mgfx::pbr::Atmosphere space{};
    space.horizonTint = space.zenithTint = space.groundTint = mgfx::math::vec3(0.0f);
    space.worldRadiance = 0.0f;
    const auto black = mgfx::pbr::packBackgroundAtmosphereBlock(space);
    const auto disabledSpace = mgfx::pbr::packAtmosphereBlock(space, false, false, 0.0f);
    ok &= expect(black.groundTint == mgfx::math::vec4(0.0f, 0.0f, 0.0f, 1.0f) &&
                 black.horizonTint == mgfx::math::vec4(0.0f) &&
                 disabledSpace.groundTint == mgfx::math::vec4(0.0f),
                 "authored black space must differ from the unconfigured zero UBO sentinel");
    space.worldRadiance = std::numeric_limits<float>::quiet_NaN();
    ok &= expect(mgfx::pbr::packBackgroundAtmosphereBlock(space).groundTint.w == 0.0f,
                 "invalid radiance must not request an authored black background");
    atmosphere.worldRadiance = std::numeric_limits<float>::quiet_NaN();
    atmosphere.pulse = std::numeric_limits<float>::infinity();
    atmosphere.horizonTint.x = -1.0f;
    const auto malformed = mgfx::pbr::packAtmosphereBlock(atmosphere, true, true,
                                                            std::numeric_limits<float>::infinity());
    ok &= expect(malformed.horizonTint.x == 0.0f && malformed.horizonTint.w == 0.0f &&
                 malformed.zenithTint.w == 0.0f && malformed.atmosControl.z == 0.0f &&
                 malformed.atmosControl.w == 0.0f,
                 "malformed atmosphere values must fail closed before GPU upload");
    const auto high = mgfx::pbr::packAtmosphereBlock(mgfx::pbr::Atmosphere{}, true, true, 5.0f);
    ok &= expect(high.atmosControl.z == 1.0f && high.atmosControl.w == 5.0f,
                 "High atmosphere payload must explicitly describe a valid environment LOD range");
    return ok;
}

bool testPostProcessUniformPackerSafety() {
    bool ok = true;
    mgfx::PostProcessConfig settings{};
    settings.exposure = 1.15f;
    settings.tonemapCurve = mgfx::pbr::TonemapCurve::ACES;
    settings.aoStrength = 0.65f;
    settings.ssrStrength = 0.50f;
    settings.vignetteStrength = 0.25f;
    settings.fxaaStrength = 1.0f;

    // 1. Basic tier must zero-gate disabled post-FX strengths and initialize aoMode.
    auto basicQuality = mgfx::RenderQuality::basic();
    basicQuality.ambientOcclusionMode = mgfx::AmbientOcclusionMode::Depth;
    const auto basicPush =
        mgfx::pbr::packPostProcessPushConstants(basicQuality, settings, 0.0f);
    const auto basicUbo =
        mgfx::pbr::packPostProcessSettingsBlock(basicQuality, settings, 1.0f);
    ok &= expect(basicPush.aoMode == mgfx::pbr::kAoModeDepth &&
                 basicPush.bloomStrength == 0.0f &&
                 basicPush.aoStrength == 0.0f &&
                 basicPush.ssrStrength == 0.0f &&
                 basicPush.vignetteStrength == 0.0f &&
                 basicUbo.fxaaStrength == 0.0f,
                 "Basic tier must deterministically initialize aoMode and zero-gate disabled strengths");

    // 2. Disabling tonemapEnabled must force curveId to Linear (0) regardless of settings.tonemapCurve.
    auto noTonemapQuality = mgfx::RenderQuality::ultra();
    noTonemapQuality.tonemapEnabled = false;
    noTonemapQuality.antialiasingFXAA = true;
    noTonemapQuality.ambientOcclusionMode = mgfx::AmbientOcclusionMode::GTAO;
    const auto ultraPush =
        mgfx::pbr::packPostProcessPushConstants(noTonemapQuality, settings, 0.35f);
    const auto ultraUbo =
        mgfx::pbr::packPostProcessSettingsBlock(noTonemapQuality, settings, 1.0f);
    ok &= expect(ultraPush.curveId == static_cast<std::int32_t>(mgfx::pbr::TonemapCurve::Linear) &&
                 ultraPush.aoMode == mgfx::pbr::kAoModeGTAO &&
                 ultraPush.bloomStrength == 0.35f &&
                 ultraPush.aoStrength == 0.65f &&
                 ultraPush.ssrStrength == 0.50f &&
                 ultraPush.vignetteStrength == 0.25f &&
                 ultraUbo.fxaaStrength == 1.0f,
                 "tonemapEnabled=false must select Linear curveId while Ultra preserves enabled strengths and GTAO mode");

    // 3. Non-finite (NaN / Inf) inputs must fail closed to finite fallbacks across push constants and UBO.
    mgfx::PostProcessConfig nanSettings{};
    nanSettings.exposure = std::numeric_limits<float>::quiet_NaN();
    nanSettings.aoStrength = std::numeric_limits<float>::infinity();
    nanSettings.chromaticAberrationStrength = std::numeric_limits<float>::quiet_NaN();
    nanSettings.sharpenStrength = -std::numeric_limits<float>::infinity();
    nanSettings.colorGradingSlope = mgfx::math::vec4(std::numeric_limits<float>::quiet_NaN());

    auto allEffectsQuality = mgfx::RenderQuality::ultra();
    allEffectsQuality.chromaticAberrationEnabled = true;
    allEffectsQuality.sharpeningEnabled = true;
    allEffectsQuality.colorGradingEnabled = true;
    const auto sanitizedPush = mgfx::pbr::packPostProcessPushConstants(
        allEffectsQuality, nanSettings, std::numeric_limits<float>::quiet_NaN());
    const auto sanitizedUbo = mgfx::pbr::packPostProcessSettingsBlock(
        allEffectsQuality, nanSettings, std::numeric_limits<float>::infinity());

    ok &= expect(sanitizedPush.exposure == 1.0f &&
                 sanitizedPush.bloomStrength == 0.0f &&
                 sanitizedPush.aoStrength == 0.0f,
                 "non-finite push-constant inputs must fall back to safe finite defaults");
    ok &= expect(sanitizedUbo.time == 0.0f &&
                 sanitizedUbo.chromaticAberrationStrength == 0.0f &&
                 sanitizedUbo.sharpenStrength == 0.0f &&
                 sanitizedUbo.colorGradingSlope == mgfx::math::vec4(1.0f),
                 "non-finite UBO settings must fall back to safe finite defaults");

    // 4. computePostProcessActiveGroupMask must return 0u on the Core Aesthetic Fast Path
    // (Basic/Mobile/Standard/High) and set corresponding group bits when optional FX groups are enabled.
    const auto highUbo =
        mgfx::pbr::packPostProcessSettingsBlock(mgfx::RenderQuality::high(), settings, 1.0f);
    ok &= expect(mgfx::pbr::computePostProcessActiveGroupMask(basicUbo) == 0u &&
                 mgfx::pbr::computePostProcessActiveGroupMask(highUbo) == 0u,
                 "computePostProcessActiveGroupMask must return 0u when only core aesthetic stages are active");

    mgfx::PostProcessConfig fxSettings{};
    fxSettings.retroCrtStrength = 0.5f;
    fxSettings.sharpenStrength = 0.4f;
    fxSettings.duotoneStrength = 0.2f;
    auto fxQuality = mgfx::RenderQuality::high();
    fxQuality.retroCrtEnabled = true;
    fxQuality.sharpeningEnabled = true;
    fxQuality.duotoneEnabled = true;
    const auto fxUbo = mgfx::pbr::packPostProcessSettingsBlock(fxQuality, fxSettings, 1.0f);
    const std::uint32_t fxMask = mgfx::pbr::computePostProcessActiveGroupMask(fxUbo);
    ok &= expect((fxMask & mgfx::pbr::kPostGroupUvDistortion) != 0u &&
                 (fxMask & mgfx::pbr::kPostGroupRawHdrStylization) == 0u &&
                 (fxMask & mgfx::pbr::kPostGroupLinearOpticalFx) != 0u &&
                 (fxMask & mgfx::pbr::kPostGroupLinearStylization) != 0u &&
                 (fxMask & mgfx::pbr::kPostGroupDisplayStylization) != 0u,
                 "computePostProcessActiveGroupMask must classify active optional FX stage groups");
    return ok;
}

bool testShaderSafetyGates() {
    bool ok = true;
    const std::string mesh = loadSource("shaders/mesh.frag");
    const std::string clouds = loadSource("shaders/lib/clouds.glsl");
    const std::string compactVertex = loadSource("shaders/mesh_compact.vert");
    const std::string regularVertex = loadSource("shaders/mesh.vert");
    const std::string instanceHeader = loadSource("include/mgfx/vk/Instance.h");
    const std::string meshPass = loadSource("src/MeshPass.cpp");
    const std::string meshLayout = loadSource("src/vk/Mesh.cpp");
    const std::string sscsComp = loadSource("shaders/sscs.comp");
    const std::string sssrComp = loadSource("shaders/sssr.comp");
    const std::string postSsr = loadSource("shaders/lib/postfx_ssr.glsl");
    const std::string volFogInjectComp = loadSource("shaders/volumetric_fog_inject.comp");
    const std::string postAo = loadSource("shaders/lib/postfx_ao.glsl");
    const std::string shadowPass = loadSource("src/ShadowPass.cpp");
    const std::string postFrag = loadSource("shaders/post.frag");
    const std::string postPass = loadSource("src/PostProcessPass.cpp");
    const std::string taaComp = loadSource("shaders/taa.comp");
    const std::string lightCullComp = loadSource("shaders/light_cull.comp");
    const std::string cullingComp = loadSource("shaders/culling.comp");
    const std::string postSscs = loadSource("shaders/lib/postfx_sscs.glsl");
    const std::string volFogAccumComp = loadSource("shaders/volumetric_fog_accum.comp");
    const std::string bloomFrag = loadSource("shaders/bloom.frag");
    const std::string motionBlurComp = loadSource("shaders/motion_blur.comp");
    const std::string vrsComp = loadSource("shaders/vrs.comp");
    const std::string skinningComp = loadSource("shaders/skinning.comp");
    const std::string sscsPass = loadSource("src/SSCSPass.cpp");
    const std::string vertexTransform = loadSource("shaders/lib/vertex_transform.glsl");
    const std::string shadowVert = loadSource("shaders/shadow.vert");
    const std::string shadowCompactVert = loadSource("shaders/shadow_compact.vert");
    const std::string shadowOpaqueVert = loadSource("shaders/shadow_opaque.vert");
    const std::string shadowCompactOpaqueVert = loadSource("shaders/shadow_compact_opaque.vert");
    const std::string hzbReduceComp = loadSource("shaders/hzb_reduce.comp");
    const std::string expHistComp = loadSource("shaders/exposure_histogram.comp");
    const std::string expAvgComp = loadSource("shaders/exposure_average.comp");
    const std::string autoExpPass = loadSource("src/AutoExposurePass.cpp");
    const std::string volFogPass = loadSource("src/VolumetricFogPass.cpp");
    const std::string taaPass = loadSource("src/TAAPass.cpp");
    const std::string postPipeline = loadSource("src/PostProcessPipeline.cpp");
    const std::string scenePass = loadSource("src/ScenePass.cpp");
    const std::string skinningPass = loadSource("src/SkinningPass.cpp");
    const std::string engineSrc = loadSource("src/Engine.cpp");
    const std::string bloomPassSrc = loadSource("src/BloomPass.cpp");
    const std::string viewOrchestratorSrc = loadSource("src/ViewOrchestrator.cpp");
    const std::string iblPassSrc = loadSource("src/IBLPass.cpp");
    const std::string textPassSrc = loadSource("src/TextPass.cpp");
    const std::string textVert = loadSource("shaders/text.vert");
    const std::string procWorldPassSrc = loadSource("src/ProceduralWorldPass.cpp");
    const std::string hzbPassSrc = loadSource("src/HZBPass.cpp");
    const std::string brdfGlsl = loadSource("shaders/lib/brdf.glsl");
    const std::string postFxaaGlsl = loadSource("shaders/lib/postfx_fxaa.glsl");
    const std::string viewUniformPackerHdr = loadSource("include/mgfx/pbr/ViewUniformPacker.h");
    const std::string cullUniformPackerHdr = loadSource("include/mgfx/pbr/CullUniformPacker.h");
    const std::string cullingPassSrc = loadSource("src/CullingPass.cpp");
    const std::string meshMatEvalGlsl = loadSource("shaders/lib/mesh_material_eval.glsl");
    const std::string meshStage1Glsl = loadSource("shaders/lib/mesh_stage1_studio.glsl");
    const std::string meshStage3Glsl = loadSource("shaders/lib/mesh_stage3_clustered.glsl");
    ok &= expect(!mesh.empty() && !clouds.empty() && !compactVertex.empty() &&
                     !regularVertex.empty() && !instanceHeader.empty() &&
                     !meshPass.empty() && !meshLayout.empty() &&
                     !sscsComp.empty() && !sssrComp.empty() && !postSsr.empty() &&
                     !volFogInjectComp.empty() && !postAo.empty() && !shadowPass.empty() &&
                     !postFrag.empty() && !postPass.empty() &&
                     !taaComp.empty() && !lightCullComp.empty() &&
                     !cullingComp.empty() && !postSscs.empty() && !volFogAccumComp.empty() &&
                     !bloomFrag.empty() && !motionBlurComp.empty() && !vrsComp.empty() &&
                     !skinningComp.empty() && !sscsPass.empty() &&
                     !vertexTransform.empty() && !shadowVert.empty() &&
                     !shadowCompactVert.empty() && !shadowOpaqueVert.empty() &&
                     !shadowCompactOpaqueVert.empty() && !hzbReduceComp.empty() &&
                     !expHistComp.empty() && !expAvgComp.empty() &&
                     !autoExpPass.empty() && !volFogPass.empty() &&
                     !taaPass.empty() && !postPipeline.empty() &&
                     !scenePass.empty() && !skinningPass.empty() &&
                     !engineSrc.empty() && !bloomPassSrc.empty() &&
                     !viewOrchestratorSrc.empty() && !iblPassSrc.empty() &&
                     !textPassSrc.empty() && !textVert.empty() &&
                     !procWorldPassSrc.empty() && !hzbPassSrc.empty() &&
                     !brdfGlsl.empty() && !postFxaaGlsl.empty() &&
                     !viewUniformPackerHdr.empty() && !cullUniformPackerHdr.empty() &&
                     !cullingPassSrc.empty() && !meshMatEvalGlsl.empty() &&
                     !meshStage1Glsl.empty() && !meshStage3Glsl.empty(),
                 "shader and pipeline source must be readable");
    const auto unlitCallPos = mesh.find("if (evaluateMeshUnlitFastPath(materialTextureFlags))");
    const auto geomEvalCallPos = mesh.find("evaluateMeshGeometryAndNormals(materialTextureFlags, s);");
    const auto unlitBranchPos = meshMatEvalGlsl.find("if (!callerUnlit && !unlitMaterial)");
    const auto ngNormPos = meshMatEvalGlsl.find("s.Ng = safeNormalizeOr(vWorldNormal, vec3(0.0, 1.0, 0.0));");
    ok &= expect(mesh.find("#include \"lib/mesh_material_eval.glsl\"") != std::string::npos &&
                     mesh.find("#include \"lib/mesh_stage1_studio.glsl\"") != std::string::npos &&
                     mesh.find("#include \"lib/mesh_stage3_clustered.glsl\"") != std::string::npos &&
                     unlitCallPos != std::string::npos &&
                     geomEvalCallPos != std::string::npos &&
                     unlitCallPos < geomEvalCallPos &&
                     unlitBranchPos != std::string::npos &&
                     ngNormPos != std::string::npos &&
                     unlitBranchPos < ngNormPos &&
                     brdfGlsl.find("V_SmithGGXCorrelatedWithViewTerm(") != std::string::npos &&
                     brdfGlsl.find("evaluateBRDFWithViewTerms(") != std::string::npos &&
                     meshMatEvalGlsl.find("s.hasActiveWeather =") != std::string::npos &&
                     meshStage1Glsl.find("evaluateBRDFWithViewTerms(") != std::string::npos &&
                     bloomPassSrc.find("if (boundPipeline != &pipeline)") != std::string::npos &&
                     bloomPassSrc.find("vk::Pipeline::setViewportAndScissor(cmd, ext);") != std::string::npos &&
                     postFxaaGlsl.find("fxaaSceneRadiance(") != std::string::npos &&
                     postFxaaGlsl.find("applyFXAANonSkyWithBloom(") != std::string::npos &&
                     postFrag.find("const vec2 invHdrSize = 1.0 / hdrResolution;") != std::string::npos &&
                     postFrag.find("applyFXAANonSkyWithBloom(linear, hdr, currentUV, bloom, invHdrSize)") != std::string::npos &&
                     viewUniformPackerHdr.find("const math::mat3 rotTransposed = glm::transpose(glm::mat3_cast(q));") != std::string::npos &&
                     engineSrc.find("if (m_packedLightsRevision != m_lightsRevision || shadowAtlasActive)") != std::string::npos &&
                     engineSrc.find("m_cachedLightSlotRevisions[fc.frameIndex] == m_lightsRevision") != std::string::npos &&
                     engineSrc.find("pbr::extractFrustumClipPlanes(viewCtx.viewProj, viewCtx.frustumPlanes);") != std::string::npos &&
                     scenePass.find("ctx.hasPrecomputedClipPlanes = true;") != std::string::npos &&
                     scenePass.find("if (needsCpuFrustumPlanes && !view.frustumPlanesValid)") != std::string::npos &&
                     cullingPassSrc.find(".precomputedClipPlanes = dispatchCtx.hasPrecomputedClipPlanes") != std::string::npos &&
                     cullUniformPackerHdr.find("if (input.precomputedClipPlanes != nullptr)") != std::string::npos &&
                     meshPass.find("const bool needsDepthSortKeys = translucentItems.size() > 1;") != std::string::npos &&
                     meshPass.find("if (m_translucentOrderScratch.size() > 1)") != std::string::npos,
                 "Phase-3 Slices 1-4 (Slices 72-75) must enforce Stage-1 BRDF view-invariant hoisting, deferred unlit Ng + unified hasActiveWeather gate, BloomPass pipeline deduplication, bloom-preserving FXAA edge blend with hoisted invHdrSize, analytical SE(3) XR view inverse, revision-gated LightSourceRegistry snapshots, per-eye frustum plane precomputation across Engine/ScenePass/CullingPass, and single-item translucent heap-sort bypass");
    ok &= expect(meshPass.find("item.cullingEligible,") != std::string::npos &&
                     hzbPassSrc.find("mipBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, m_mips, 0, 1 };") != std::string::npos &&
                     viewOrchestratorSrc.find("m_cachedViewBlocks[slotIdx]") != std::string::npos &&
                     viewOrchestratorSrc.find("m_viewBufferValid[slotIdx]") != std::string::npos &&
                     viewOrchestratorSrc.find("kIdentityShadowLightMatrices") != std::string::npos &&
                     shadowPass.find("activeBindingState") != std::string::npos &&
                     shadowPass.find("&atlasBindingState") != std::string::npos,
                 "Slices 59-62 must enforce per-item translucent CPU frustum culling, whole-chain HZB discard barrier consolidation, per-slot ViewBlock UBO caching, and cross-bucket/cross-tile ShadowPass DrawBindingState reuse");
    ok &= expect(procWorldPassSrc.find("std::array<VkRenderingAttachmentInfo, 3> colorAtts{};") != std::string::npos &&
                     procWorldPassSrc.find("m_boundTemporalViews[historyIndex] != prevImageView") != std::string::npos &&
                     taaPass.find("resolvedBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;") != std::string::npos &&
                     taaPass.find("resolvedBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;") != std::string::npos &&
                     taaPass.find("historyBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;") != std::string::npos &&
                     taaPass.find("historyBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;") != std::string::npos &&
                     scenePass.find("const bool needsCpuFrustumPlanes =") != std::string::npos &&
                     scenePass.find("pbr::extractFrustumClipPlanes(view.viewProj, viewFrustumPlanes);") != std::string::npos &&
                     shadowPass.find("m_cascadeLightMatrices[c], m_cascadeFrustumPlanes[c].data());") != std::string::npos &&
                     shadowPass.find("m_shadowedLightMatrices[t], m_shadowedLightFrustumPlanes[t].data());") != std::string::npos &&
                     engineSrc.find("m_cachedAtmosBlocks[fc.frameIndex]") != std::string::npos &&
                     engineSrc.find("m_atmosBufferValid[fc.frameIndex]") != std::string::npos,
                 "Slices 55-58 must enforce zero-allocation ProceduralWorldPass attachments, temporal view handle caching, TAA compute-to-copy and copy-to-sample exits, gated single-matrix frustum plane extraction, and per-slot AtmosphereBlock UBO caching");
    const auto albedoFetchPos = meshMatEvalGlsl.find("sampled = texture(albedoSampler, s.uv);");
    const auto normalFetchPos = meshMatEvalGlsl.find("vec3 nT = texture(normalSampler, s.uv).xyz * 2.0 - 1.0;");
    ok &= expect(albedoFetchPos != std::string::npos &&
                     normalFetchPos != std::string::npos &&
                     albedoFetchPos < ngNormPos &&
                     ngNormPos < normalFetchPos &&
                     meshMatEvalGlsl.find("s.hasClearcoatLobe =") != std::string::npos &&
                     meshPass.find("drawIndex.translucentBucketBounds()") != std::string::npos &&
                     engineSrc.find("pbr::Atmosphere Engine::updateSnapshots(") != std::string::npos &&
                     engineSrc.find("const auto activeAtmosphere = updateSnapshots(fc);") != std::string::npos &&
                     postPass.find("m_boundHandles") != std::string::npos &&
                     postPass.find("settingsSlot.cached") != std::string::npos &&
                     bloomPassSrc.find("mip.boundSampleView != mip.view") != std::string::npos &&
                     bloomPassSrc.find("target.boundPostFullView != target.fullView") != std::string::npos &&
                     viewOrchestratorSrc.find("m_boundViewHandles") != std::string::npos &&
                     iblPassSrc.find("defaultIrradianceSampleTable()") != std::string::npos &&
                     iblPassSrc.find("defaultRadianceAzimuthTable()") != std::string::npos &&
                     textPassSrc.find("Single-pass glyph layout & emission") != std::string::npos &&
                     textVert.find("kQuadCorners[gl_VertexIndex % 6]") != std::string::npos &&
                     textVert.find("mix(inInstNdcRect.xy, inInstNdcRect.zw, corner)") != std::string::npos &&
                     textVert.find("mix(inInstAtlasUv.xy, inInstAtlasUv.zw, corner)") != std::string::npos,
                 "Slices 50-54 must enforce early cutout discard before normal mapping, clearcoat normal gating, translucent bucket bounds, deduplicated weather/UBO writes, dirty-handle descriptor caching, precomputed IBL Hammersley tables, and single-pass compact procedural glyph emission");
    ok &= expect(vertexTransform.find("transformWorldNormalCofactor(") != std::string::npos &&
                     vertexTransform.find("mgfxHasValidSkinWeights(") != std::string::npos &&
                     vertexTransform.find("applyFoliageWindOffset(") != std::string::npos &&
                     regularVertex.find("transformWorldNormalCofactor(") != std::string::npos &&
                     compactVertex.find("transformWorldNormalCofactor(") != std::string::npos &&
                     shadowVert.find("mgfxHasValidSkinWeights(") != std::string::npos &&
                     shadowCompactVert.find("mgfxHasValidSkinWeights(") != std::string::npos &&
                     shadowOpaqueVert.find("mgfxHasValidSkinWeights(") != std::string::npos &&
                     shadowOpaqueVert.find("applyFoliageWindOffset(") != std::string::npos &&
                     shadowCompactOpaqueVert.find("mgfxHasValidSkinWeights(") != std::string::npos &&
                     shadowCompactOpaqueVert.find("applyFoliageWindOffset(") != std::string::npos &&
                     expHistComp.find("if (localCount > 0u)") != std::string::npos &&
                     expAvgComp.find("clamp(exposure, pc.minimumGain, pc.maximumGain)") != std::string::npos &&
                     autoExpPass.find("m_boundDescriptors") != std::string::npos &&
                     volFogPass.find("barrierInjectToAccum") != std::string::npos &&
                     taaPass.find("TAAPass::prepareView") != std::string::npos &&
                     taaPass.find("TAAPass::recordDispatch") != std::string::npos &&
                     postPipeline.find("m_taaPass->prepareView(") != std::string::npos &&
                     postPipeline.find("m_taaPass->recordDispatch(") != std::string::npos &&
                     scenePass.find("viewFrustumPlanes") != std::string::npos &&
                     scenePass.find("ensureSkinningPass()") != std::string::npos &&
                     skinningPass.find("m_allocatedSetsPerFrame") != std::string::npos &&
                     meshPass.find("pbr::computeViewSpaceZ(") != std::string::npos &&
                     meshPass.find("sameMeshPushConstantsExact(") != std::string::npos &&
                     meshPass.find("pbr::classifyBucketFrustum(") != std::string::npos &&
                     shadowPass.find("pbr::classifyBucketFrustum(") != std::string::npos &&
                     lightCullComp.find("sLightViewPosRadius") != std::string::npos &&
                     lightCullComp.find("if (visibleCount > 0u)") != std::string::npos &&
                     volFogInjectComp.find("INV_LOG_CLUSTER_DEPTH_RATIO") != std::string::npos,
                 "Slices 41-49 must wire per-eye/bucket CPU frustum culling, push-constant deduplication, cofactor/skinning/wind vertex transforms across all 6 vertex shaders, shared-memory light batching, and lazy SkinningPass initialization");
    // HZB footprints are checked numerically against independent depth oracles
    // in hzb_visibility_gpu_contract, not by requiring a particular GLSL fetch.
    ok &= expect(cullingComp.find("wasVisible[historyIndex] = visible ? 1u : 0u;") != std::string::npos &&
                     cullingComp.find("return visible && !visibleLastFrame;") != std::string::npos &&
                     cullingComp.find("pc.proj[0] * diam") != std::string::npos &&
                     postSscs.find("clipPos += clipStep;") != std::string::npos &&
                     sscsPass.find("vkCmdClearColorImage") != std::string::npos &&
                     volFogAccumComp.find("sliceDepthRatio") != std::string::npos &&
                     volFogAccumComp.find("sanitizeSliceProps(") != std::string::npos &&
                     taaComp.find("if (x == 0 && y == 0)") != std::string::npos &&
                     taaComp.find("m1 += cYCoCg;") != std::string::npos &&
                     bloomFrag.find("sanitizeBloomTap(") != std::string::npos &&
                     motionBlurComp.find("sanitizeVelocity(") != std::string::npos &&
                     vrsComp.find("float minLuma = 65504.0;") != std::string::npos &&
                     skinningComp.find("safeNormalizeOr(") != std::string::npos,
                 "Slices 30-35 shaders and passes must enforce 2-phase HZB history closure, clip-space raymarching, exponential fog recurrence, TAA center-tap reuse, and NaN/HDR sanitization");
    ok &= expect(sssrComp.find("pc.dispatchExtent") != std::string::npos &&
                     sssrComp.find("pc.resolutionDivisor") != std::string::npos &&
                     taaComp.find("sanitizeHDR(") != std::string::npos &&
                     lightCullComp.find("testSphereZSlice(") != std::string::npos &&
                     lightCullComp.find("testSphereSpotCone(") != std::string::npos,
                 "sssr.comp, taa.comp, and light_cull.comp must enforce resolution-divisor dispatch, HDR NaN sanitization, and Z-slice/spot-cone culling");
    ok &= expect(postFrag.find("constant_id = 64) const bool enable_sharpening") != std::string::npos &&
                     postFrag.find("constant_id = 65) const bool enable_lensDroplets") != std::string::npos &&
                     postFrag.find("constant_id = 66) const bool enable_caustics") != std::string::npos &&
                     postFrag.find("constant_id = 67) const bool enable_harmonicField") != std::string::npos &&
                     postFrag.find("constant_id = 68) const bool enable_softwareSrgbEncode") != std::string::npos &&
                     postFrag.find("kAnyUvDistortionEnabled") != std::string::npos &&
                     postFrag.find("if (enable_fxaa && !isSky && settings.fxaaStrength > 0.0)") != std::string::npos,
                 "post.frag must retain all 68 effect IDs, terminal encoding and the FXAA sky bypass");
    // Exercise the canonical host packer; native specialization entries and
    // ownership are checked by test_post_pipeline_owner, not private struct names.
    for (const auto& selected : mgfx::kPostEffectCatalog) {
        mgfx::RenderQuality quality{};
        for (const auto& effect : mgfx::kPostEffectCatalog)
            quality.*(effect.enabledFlag) = effect.specializationId == selected.specializationId;
        const auto values = mgfx::makePostSpecializationValues(quality, true);
        for (const auto& effect : mgfx::kPostEffectCatalog)
            ok &= expect(values[effect.specializationId] ==
                             (effect.specializationId == selected.specializationId ? 1U : 0U),
                         "each post flag must select exactly its shader specialization ID");
        ok &= expect(values[mgfx::kPostSoftwareSrgbSpecializationId] == 1U,
                     "output encoding must remain independent of post effect flags");
    }
    ok &= expect(meshStage3Glsl.find("bool noShadows = (pc.featureFlags & 1u) != 0u")
                     != std::string::npos,
                 "mesh shader must derive its shadow read gate from feature flags");
    ok &= expect(meshStage3Glsl.find("if (!noShadows)") != std::string::npos &&
                     meshStage3Glsl.find("if (!any(greaterThan(lobe, vec3(0.0)))) continue;")
                         != std::string::npos &&
                     meshStage3Glsl.find("if (sscs <= 0.0) return 0.0;") != std::string::npos,
                 "all clustered direct-light shadow samples must be gated and short-circuited when unlit or contact-shadowed");
    ok &= expect(sscsComp.find("sampleClip += clipStep;") != std::string::npos &&
                     sscsComp.find("imageSize(outMask)") != std::string::npos &&
                     sssrComp.find("clip += clipStep;") != std::string::npos &&
                     postSsr.find("clip += clipStep;") != std::string::npos &&
                     postSsr.find("mix(loClip, hiClip, 0.5)") != std::string::npos,
                 "screen-space raymarching shaders must step linearly in homogeneous clip space and size SSCS dispatch by outMask");
    ok &= expect(volFogInjectComp.find("centerFarClip = view.invViewProjection[2] + view.invViewProjection[3]")
                     != std::string::npos &&
                     volFogInjectComp.find("rayFarClip = centerFarClip") != std::string::npos &&
                     volFogInjectComp.find("viewDirOut = rayDir") != std::string::npos &&
                     postAo.find("clipStepX") != std::string::npos &&
                     postAo.find("clipStepY") != std::string::npos &&
                     postAo.find("sampleClip = centerClip") != std::string::npos,
                 "volumetric fog injection and GTAO shaders must hoist uniform/column clip-space differentials");
    ok &= expect(shadowPass.find("pbr::extractFrustumClipPlanes") != std::string::npos &&
                     shadowPass.find("activeFrustumPlanes") != std::string::npos &&
                     shadowPass.find("pbr::computeCascadeLightSpaceMatricesPack") != std::string::npos &&
                     shadowPass.find("sci.compareEnable = VK_TRUE") != std::string::npos &&
                     shadowPass.find("VK_COMPARE_OP_LESS_OR_EQUAL") != std::string::npos &&
                     meshPass.find("pbr::isShadowCasterWithinFrustum") != std::string::npos &&
                     mesh.find("uniform sampler2DShadow shadowMaps[3]") != std::string::npos &&
                     mesh.find("uniform sampler2DShadow shadowAtlas") != std::string::npos &&
                     volFogInjectComp.find("uniform sampler2DShadow shadowAtlas") != std::string::npos &&
                     meshStage3Glsl.find("kPCSSLightWidth, txSz, rot") != std::string::npos,
                 "ShadowPass, MeshPass, mesh.frag, and volumetric_fog_inject.comp must wire CPU shadow frustum culling, texel-snapped cascades, hardware sampler2DShadow depth compare, and hoisted PCSS texel sizes");
    ok &= expect(mesh.find("min(sanitizeHdr(ambient), vec3(64.0))")
                     != std::string::npos,
                 "ambient PBR lobe must be bounded before HDR composition");
    ok &= expect(mesh.find("min(sanitizeHdr(direct), vec3(64.0))")
                     != std::string::npos,
                 "direct-light PBR lobe must be bounded before HDR composition");
    ok &= expect(clouds.find("!(cloudCoverage > 0.01)") != std::string::npos,
                 "cloud coverage must fail closed for non-finite values");
    ok &= expect(mesh.find("#include \"lib/clouds.glsl\"") == std::string::npos &&
                     mesh.find("applyProceduralClouds(sky") == std::string::npos,
                 "mesh ambient must not execute presentation cloud raymarching per material fragment");
    ok &= expect(compactVertex.find("layout(location = 5)  in vec4 inInstPosRadius")
                     != std::string::npos &&
                     compactVertex.find("layout(location = 8)  in vec4 inInstVelocity")
                     != std::string::npos,
                 "compact vertex shader must declare its compact-instance ABI");
    ok &= expect(meshPass.find("isCompact ? vk::compactVertexInputDescription()")
                     != std::string::npos,
                 "compact mesh pipeline must select its matching vertex ABI");
    ok &= expect(meshPass.find("MGFX_MESH_STABLE_BASE") != std::string::npos &&
                     meshPass.find("MGFX_MESH_LIGHTING_STAGE\", \"1") != std::string::npos &&
                     meshPass.find("stableVertexDefines") != std::string::npos &&
                     meshPass.find("stableFragmentDefines") != std::string::npos &&
                     mesh.find("//!variant MGFX_MESH_STABLE_BASE=1") != std::string::npos &&
                     mesh.find("//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=1")
                         != std::string::npos &&
                     mesh.find("//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_LIGHTING_STAGE=2")
                         != std::string::npos &&
                     mesh.find("MGFX_MESH_AMBIENT_STAGE=1") != std::string::npos &&
                     mesh.find("//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_NORMAL_GBUFFER=0")
                         != std::string::npos &&
                     compactVertex.find("//!variant MGFX_MESH_STABLE_BASE=1")
                         != std::string::npos &&
                     compactVertex.find("layout(location = 9) out float vReliefCurvature")
                         != std::string::npos,
                 "stable fallback must select a matched shader-interface variant");
    ok &= expect(meshPass.find("mesh.vert\", stableVertexDefines") != std::string::npos &&
                     meshPass.find("mesh_compact.vert\", stableVertexDefines") != std::string::npos &&
                     meshPass.find("mesh.frag\", stableFragmentDefines") != std::string::npos,
                 "fragment-only lighting variants must never leak into vertex artifact names");
    ok &= expect(mesh.find("#if MGFX_MESH_LIGHTING_STAGE == 0") != std::string::npos &&
                     mesh.find("#if MGFX_MESH_LIGHTING_STAGE == 1") != std::string::npos &&
                     mesh.find("#if MGFX_MESH_LIGHTING_STAGE == 2") != std::string::npos &&
                     meshStage3Glsl.find("#if MGFX_MESH_AMBIENT_STAGE == 1") != std::string::npos &&
                     mesh.find("evaluateMeshEmissiveAndExtensions(materialTextureFlags, s);") != std::string::npos &&
                     meshMatEvalGlsl.find("void evaluateMeshEmissiveAndExtensions(") != std::string::npos,
                 "PBR recovery must retain independently testable material and lighting stages");
    ok &= expect(meshLayout.find("VertexInputDescription compactVertexInputDescription()")
                     != std::string::npos &&
                     meshLayout.find("sizeof(CompactInstanceData)") != std::string::npos,
                 "compact layout must retain its own binding stride");
    ok &= expect(meshLayout.find("sizeof(InstanceData)") != std::string::npos &&
                     meshLayout.find("offsetof(InstanceData, baseColorTint)") != std::string::npos &&
                     meshLayout.find("offsetof(CompactInstanceData, posRadius)") != std::string::npos,
                 "Vulkan input descriptions must derive offsets and strides from C++ ABI records");
    ok &= expect(regularVertex.find("Per-vertex   binding 0, 96 B stride") != std::string::npos &&
                     regularVertex.find("Per-instance binding 1, 112 B stride") != std::string::npos &&
                     compactVertex.find("Per-instance binding 1, 64 B stride") != std::string::npos &&
                     instanceHeader.find("sizeof(InstanceData) == 112") != std::string::npos,
                 "shader ABI documentation must not reintroduce stale 96-byte instance claims");
    return ok;
}

bool testViewAndLightUniformPackerSafety() {
    bool ok = true;

    // 1. LightSourceRegistry::occupiedSpan() must track high-water slot index
    // (including sparse slots) and packSpanInto() must guard against zero-length directions.
    mgfx::pbr::LightSourceRegistry reg{};
    ok &= expect(reg.occupiedSpan() == 0u,
                 "empty LightSourceRegistry must report occupiedSpan() == 0");
    reg.slots[3].kind = mgfx::pbr::LightKind::Directional;
    reg.slots[3].positionOrDirection = mgfx::math::vec3(0.0f);  // degenerate zero direction
    reg.slots[3].spotDirection = mgfx::math::vec3(0.0f);        // degenerate zero spot direction
    reg.slots[3].radiance = std::numeric_limits<float>::quiet_NaN();
    ok &= expect(reg.occupiedSpan() == 4u,
                 "sparse LightSourceRegistry with slot 3 occupied must report occupiedSpan() == 4");

    std::array<mgfx::pbr::GPULightBlock, 8> packedLights{};
    reg.packSpanInto(packedLights, reg.occupiedSpan());
    ok &= expect(static_cast<int>(packedLights[0].positionKind.w) ==
                     static_cast<int>(mgfx::pbr::LightKind::None) &&
                 static_cast<int>(packedLights[3].positionKind.w) ==
                     static_cast<int>(mgfx::pbr::LightKind::Directional) &&
                 std::isfinite(packedLights[3].positionKind.x) &&
                 std::isfinite(packedLights[3].positionKind.y) &&
                 std::isfinite(packedLights[3].positionKind.z) &&
                 std::isfinite(packedLights[3].spotParams.x) &&
                 packedLights[3].colorRadiance.x == 0.0f,
                 "packSpanInto must sanitize zero-length light directions and NaN radiance");

    // 2. Degenerate Camera (eye == target, zero up, NaN fov) must produce finite matrices.
    mgfx::Camera degenerateCam{};
    degenerateCam.eye = mgfx::math::vec3(1.0f, 2.0f, 3.0f);
    degenerateCam.target = mgfx::math::vec3(1.0f, 2.0f, 3.0f);
    degenerateCam.up = mgfx::math::vec3(0.0f);
    degenerateCam.fovYRad = std::numeric_limits<float>::quiet_NaN();
    const auto resolved = mgfx::pbr::resolveCameraViewMatrices(
        degenerateCam, 0.0f,
        mgfx::math::vec2(std::numeric_limits<float>::quiet_NaN()));
    ok &= expect(mgfx::pbr::isMat4Finite(resolved.view) &&
                 mgfx::pbr::isMat4Finite(resolved.projection) &&
                 mgfx::pbr::isMat4Finite(resolved.viewProjection) &&
                 mgfx::pbr::isMat4Finite(resolved.invViewProjection),
                 "resolveCameraViewMatrices must survive eye==target, zero up, and NaN fov/jitter");

    const float xrFov[4]{-0.8f, 0.8f, 0.9f, -0.7f};
    const float xrZeroQuat[4]{0.0f, 0.0f, 0.0f, 0.0f};
    const float xrPos[3]{2.0f, 1.6f, -1.5f};
    const mgfx::Camera xrShadowCam = mgfx::pbr::resolveXrPoseShadowCamera(
        degenerateCam, xrFov, xrZeroQuat, xrPos);
    ok &= expect(xrShadowCam.eye == mgfx::math::vec3(2.0f, 1.6f, -1.5f) &&
                 glm::length(xrShadowCam.target - xrShadowCam.eye) > 0.99f &&
                 std::isfinite(xrShadowCam.fovYRad) &&
                 xrShadowCam.fovYRad > 1.7f,
                 "resolveXrPoseShadowCamera must map XR head pose and FOV to a valid shadow frustum camera");

    // 3. packViewUniformBlock must gate disabled volumetrics/clouds and sanitize NaN inputs.
    mgfx::pbr::ViewPackerPolicy policy{
        .volumetricLighting = false,
        .volumetricClouds = false,
        .shadowFilterMode = std::numeric_limits<float>::infinity(),
    };
    mgfx::pbr::ViewPackerFrameInput input{};
    input.matrices = resolved;
    input.weather.wetness = 2.5f;
    input.weather.cloudCoverage = 0.85f;
    input.weather.windSpeed = std::numeric_limits<float>::quiet_NaN();
    input.firstDirToSun = mgfx::math::vec3(0.0f);
    input.volumetric.strength = 0.9f;
    input.volumetric.phaseG = 5.0f;
    const mgfx::pbr::ViewBlock vb = mgfx::pbr::packViewUniformBlock(policy, input);
    ok &= expect(vb.volParams.x == 0.0f &&
                 vb.volTint.w == 0.0f &&
                 vb.sunColorScatter.w == 0.0f &&
                 vb.weatherParams.x == 1.0f &&
                 vb.weatherParams.w == 0.0f &&
                 vb.sunDirParam.y == 1.0f &&
                 vb.sunDirParam.w == 0.99f &&
                 vb.shadowAtlasParams.y == 0.0f &&
                 std::isfinite(vb.windParams.x),
                 "packViewUniformBlock must gate disabled volumetrics/clouds and clamp/sanitize inputs");
    return ok;
}

bool testCullAndLightCullUniformPackerSafety() {
    bool ok = true;

    // 1. LightCullUniformPacker must survive singular/NaN projection matrices
    // and degenerate zNear/zFar inputs while preserving valid logarithmic slices.
    mgfx::math::mat4 singularProj(0.0f);
    const auto lightCullPc = mgfx::pbr::packLightCullPushConstants(
        mgfx::math::mat4(std::numeric_limits<float>::quiet_NaN()),
        singularProj, 0u, 0u,
        -5.0f, -10.0f, 0u);
    ok &= expect(mgfx::pbr::isMat4Finite(lightCullPc.view) &&
                 mgfx::pbr::isMat4Finite(lightCullPc.invProj) &&
                 lightCullPc.screenDims[0] == 1u &&
                 lightCullPc.screenDims[1] == 1u &&
                 lightCullPc.zNear > 0.0f &&
                 lightCullPc.zFar > lightCullPc.zNear &&
                 std::isfinite(lightCullPc.scale) &&
                 std::isfinite(lightCullPc.bias),
                 "packLightCullPushConstants must sanitize NaN/singular matrices and degenerate zNear/zFar");

    // 2. CullUniformPacker frustum planes must admit spheres inside the camera frustum
    // and reject spheres behind or outside the frustum.
    mgfx::Camera validCam{};
    validCam.eye = mgfx::math::vec3(0.0f, 0.0f, 5.0f);
    validCam.target = mgfx::math::vec3(0.0f, 0.0f, 0.0f);
    validCam.up = mgfx::math::vec3(0.0f, 1.0f, 0.0f);
    validCam.fovYRad = mgfx::math::radians(60.0f);
    validCam.znear = 0.1f;
    validCam.zfar = 100.0f;
    const auto validMatrices = mgfx::pbr::resolveCameraViewMatrices(validCam, 16.0f / 9.0f);
    const auto cullPc = mgfx::pbr::packCullingPushConstants({
        .view = validMatrices.view,
        .proj = validMatrices.projection,
        .drawCount = 130u,
        .outOffset = 0u,
        .cullMode = 1u,
        .historyBase = 0u,
        .hzbWidth = std::numeric_limits<float>::quiet_NaN(),
        .hzbHeight = -4.0f,
    });
    ok &= expect(cullPc.hzbWidth == 1.0f && cullPc.hzbHeight == 1.0f &&
                 mgfx::pbr::computeCullingWorkgroupCount(0u) == 0u &&
                 mgfx::pbr::computeCullingWorkgroupCount(64u) == 1u &&
                 mgfx::pbr::computeCullingWorkgroupCount(130u) == 3u,
                 "packCullingPushConstants and computeCullingWorkgroupCount must sanitize HZB dimensions and ceil-divide draw counts");

    const mgfx::math::BoundingSphere insideSphere{mgfx::math::vec3(0.0f, 0.0f, 0.0f), 0.5f};
    const mgfx::math::BoundingSphere behindSphere{mgfx::math::vec3(0.0f, 0.0f, 10.0f), 0.5f};
    const mgfx::math::BoundingSphere farRightSphere{mgfx::math::vec3(50.0f, 0.0f, 0.0f), 0.5f};
    ok &= expect(mgfx::pbr::testSphereAgainstFrustumPlanes(insideSphere, cullPc.clipPlanes) &&
                 !mgfx::pbr::testSphereAgainstFrustumPlanes(behindSphere, cullPc.clipPlanes) &&
                 !mgfx::pbr::testSphereAgainstFrustumPlanes(farRightSphere, cullPc.clipPlanes),
                 "extractFrustumClipPlanes must admit in-frustum spheres and reject behind/off-side spheres");

    // 3. transformBoundingSphereToWorld must scale radius by maximum axis length and sanitize NaNs.
    mgfx::math::mat4 nonUniformScale = glm::translate(mgfx::math::mat4(1.0f), mgfx::math::vec3(2.0f, 3.0f, 4.0f));
    nonUniformScale = glm::scale(nonUniformScale, mgfx::math::vec3(2.0f, 5.0f, 3.0f));
    const auto worldBounds = mgfx::pbr::transformBoundingSphereToWorld(
        mgfx::math::BoundingSphere{mgfx::math::vec3(1.0f, 0.0f, 0.0f), 2.0f},
        nonUniformScale);
    ok &= expect( std::abs(worldBounds.center.x - 4.0f) < 1e-4f &&
                  std::abs(worldBounds.center.y - 3.0f) < 1e-4f &&
                  std::abs(worldBounds.center.z - 4.0f) < 1e-4f &&
                  std::abs(worldBounds.radius - 10.0f) < 1e-4f,
                  "transformBoundingSphereToWorld must transform center and scale radius by max basis axis");

    const auto nanBounds = mgfx::pbr::transformBoundingSphereToWorld(
        mgfx::math::BoundingSphere{
            mgfx::math::vec3(std::numeric_limits<float>::quiet_NaN()),
            -5.0f},
        mgfx::math::mat4(std::numeric_limits<float>::quiet_NaN()));
    ok &= expect(std::isfinite(nanBounds.center.x) &&
                 std::isfinite(nanBounds.center.y) &&
                 std::isfinite(nanBounds.center.z) &&
                 nanBounds.radius == 0.0f,
                 "transformBoundingSphereToWorld must sanitize NaN transforms and negative radii");

    // 4. isShadowCasterWithinFrustum must cull out-of-frustum bounds while failing open
    // for non-cullable, indirect, skinned, or null-plane inputs.
    ok &= expect(mgfx::pbr::isShadowCasterWithinFrustum(
                     insideSphere, mgfx::math::mat4(1.0f), true, false, false, cullPc.clipPlanes) &&
                 !mgfx::pbr::isShadowCasterWithinFrustum(
                     behindSphere, mgfx::math::mat4(1.0f), true, false, false, cullPc.clipPlanes) &&
                 !mgfx::pbr::isShadowCasterWithinFrustum(
                     farRightSphere, mgfx::math::mat4(1.0f), true, false, false, cullPc.clipPlanes) &&
                 mgfx::pbr::isShadowCasterWithinFrustum(
                     behindSphere, mgfx::math::mat4(1.0f), false, false, false, cullPc.clipPlanes) &&
                 mgfx::pbr::isShadowCasterWithinFrustum(
                     behindSphere, mgfx::math::mat4(1.0f), true, true, false, cullPc.clipPlanes) &&
                 mgfx::pbr::isShadowCasterWithinFrustum(
                     behindSphere, mgfx::math::mat4(1.0f), true, false, true, cullPc.clipPlanes) &&
                 mgfx::pbr::isShadowCasterWithinFrustum(
                     behindSphere, mgfx::math::mat4(1.0f), true, false, false, nullptr),
                 "isShadowCasterWithinFrustum must cull out-of-frustum casters and fail open when ineligible");
    return ok;
}

bool testFrameDrawIndexStateSorting() {
    bool ok = true;

    const auto* meshA = reinterpret_cast<const mgfx::vk::Mesh*>(std::uintptr_t{0x1000});
    const auto* meshB = reinterpret_cast<const mgfx::vk::Mesh*>(std::uintptr_t{0x2000});

    // Interleaved opaque draws:
    //   [0]: material=2, mesh=meshB
    //   [1]: material=1, mesh=meshA
    //   [2]: translucent (must stay in submission order)
    //   [3]: material=2, mesh=meshA
    //   [4]: material=1, mesh=meshA (must coalesce next to [1])
    //   [5]: material=2, mesh=meshB (must coalesce next to [0])
    std::vector<mgfx::Drawable::Item> items(6);
    // This is a positive sorting/culling fixture, so provide authored spheres.
    // Default zero-radius bounds deliberately select conservative direct replay.
    for (auto& item : items) item.bounds.radius = 1.0f;
    items[0].material = 2u;
    items[0].mesh = meshB;
    items[0].multiDrawPacketEligible = true;

    items[1].material = 1u;
    items[1].mesh = meshA;
    items[1].multiDrawPacketEligible = true;

    items[2].translucent = true;
    items[2].material = 9u;
    items[2].mesh = meshA;

    items[3].material = 2u;
    items[3].mesh = meshA;
    items[3].multiDrawPacketEligible = true;

    items[4].material = 1u;
    items[4].mesh = meshA;
    items[4].multiDrawPacketEligible = true;

    items[5].material = 2u;
    items[5].mesh = meshB;
    items[5].multiDrawPacketEligible = true;

    mgfx::FrameDrawIndex drawIndex{};
    drawIndex.rebuild(items);

    const auto early = drawIndex.opaqueIndices(
        mgfx::OpaqueDrawPhase::Early,
        mgfx::FrameDrawIndex::OpaqueBucket::CoreSingleFull);
    const auto late = drawIndex.opaqueIndices(
        mgfx::OpaqueDrawPhase::Late,
        mgfx::FrameDrawIndex::OpaqueBucket::CoreSingleFull);
    const auto culling = drawIndex.genericCullingIndices();
    const auto translucent = drawIndex.translucentIndices();
    const auto shadow = drawIndex.shadowIndices(
        mgfx::FrameDrawIndex::ShadowBucket::FullSingleOpaque);

    // Expected opaque order by (material, mesh, rawIndex):
    //   (1, meshA): [1, 4]
    //   (2, meshA): [3]
    //   (2, meshB): [0, 5]
    ok &= expect(early.size() == 5u &&
                 early[0] == 1u && early[1] == 4u &&
                 early[2] == 3u &&
                 early[3] == 0u && early[4] == 5u,
                 "FrameDrawIndex must sort opaqueEarly by (material, mesh) while preserving relative order");
    ok &= expect(late.size() == 5u &&
                 late[0] == 1u && late[1] == 4u &&
                 late[2] == 3u &&
                 late[3] == 0u && late[4] == 5u,
                 "FrameDrawIndex must sort opaqueLate identically to opaqueEarly");
    ok &= expect(culling.size() == 5u &&
                 items[1].cullingIndex == 0u &&
                 items[4].cullingIndex == 1u &&
                 items[3].cullingIndex == 2u &&
                 items[0].cullingIndex == 3u &&
                 items[5].cullingIndex == 4u,
                 "FrameDrawIndex must assign contiguous cullingIndex values in state-sorted order for multi-draw coalescing");
    ok &= expect(translucent.size() == 1u && translucent[0] == 2u &&
                 items[2].cullingIndex == mgfx::Drawable::Item::kNoCullingIndex,
                 "FrameDrawIndex must preserve translucent submission order and exclude it from culling");

    // Expected opaque shadow order by (mesh, rawIndex) since opaque shadows do not bind material Set 1:
    //   (meshA): [1, 3, 4]
    //   (meshB): [0, 5]
    ok &= expect(shadow.size() == 5u &&
                 shadow[0] == 1u && shadow[1] == 3u && shadow[2] == 4u &&
                 shadow[3] == 0u && shadow[4] == 5u,
                 "FrameDrawIndex must group non-alpha-tested shadow buckets by mesh across materials");
    return ok;
}

bool testFrameDrawIndexViewMasks() {
    std::vector<mgfx::Drawable::Item> items(7);
    for (auto& item : items) item.bounds.radius = 1.0f;
    items[0].viewMask = mgfx::kDrawViewMain;
    items[1].viewMask = mgfx::kDrawViewShadow;
    items[2].viewMask = mgfx::kDrawViewReflection;
    // Item 3 keeps the default kDrawViewAll.
    items[4].viewMask = mgfx::kDrawViewMain | mgfx::kDrawViewShadow;
    items[4].featureFlags = mgfx::pbr::kFeatureFlagNoShadows;
    items[5].viewMask = mgfx::kDrawViewReflection;
    items[5].translucent = true;
    items[5].usesRefraction = true;
    items[5].featureFlags = mgfx::pbr::kFeatureFlagPlanarReflection;
    items[6].viewMask = mgfx::kDrawViewMain;
    items[6].translucent = true;

    mgfx::FrameDrawIndex index{};
    index.rebuild(items);
    const auto early = index.opaqueIndices(mgfx::OpaqueDrawPhase::Early,
        mgfx::FrameDrawIndex::OpaqueBucket::CoreSingleFull);
    const auto shadow = index.shadowIndices(
        mgfx::FrameDrawIndex::ShadowBucket::FullSingleOpaque);
    const auto translucent = index.translucentIndices();
    const auto contains = [](auto span, std::uint32_t value) {
        return std::find(span.begin(), span.end(), value) != span.end();
    };
    bool ok = expect(early.size() == 3u && contains(early, 0u) &&
                     contains(early, 3u) && contains(early, 4u),
                     "main opaque membership must honor its view bit and default-all mask");
    ok &= expect(shadow.size() == 2u && contains(shadow, 1u) && contains(shadow, 3u),
                 "shadow membership must be independent of main and honor NoShadows");
    ok &= expect(translucent.size() == 1u && translucent[0] == 6u &&
                 !index.hasRefractionConsumers() && !index.hasPlanarReflectionConsumers(),
                 "non-main translucent items must not create main scene-color demand");
    ok &= expect(index.genericCullingIndices().size() == 3u &&
                 items[1].cullingIndex == mgfx::Drawable::Item::kNoCullingIndex &&
                 items[2].cullingIndex == mgfx::Drawable::Item::kNoCullingIndex,
                 "shadow-only and reflection-only draws must not use main culling commands");

    items[0].viewMask = mgfx::kDrawViewShadow;
    items[5].viewMask = mgfx::kDrawViewMain;
    index.rebuild(items);
    ok &= expect(items[0].cullingIndex == mgfx::Drawable::Item::kNoCullingIndex &&
                 index.hasRefractionConsumers() && !index.hasPlanarReflectionConsumers() &&
                 index.translucentIndices().size() == 2u,
                 "non-water refraction must not request planar reflection");
    items[5].usesSceneDepthWater = true;
    index.rebuild(items);
    ok &= expect(index.hasRefractionConsumers() && index.hasPlanarReflectionConsumers(),
                 "main scene-depth water must request its planar reflection");
    items[5].featureFlags |= mgfx::pbr::kFeatureFlagWaterSurfaceOnly;
    index.rebuild(items);
    ok &= expect(!index.hasRefractionConsumers() && index.hasPlanarReflectionConsumers(),
                 "surface-only water must request planar reflection without scene-color capture");
    items[5].usesRefraction = false;
    index.rebuild(items);
    ok &= expect(!index.hasPlanarReflectionConsumers(),
                 "surface-only water with no transmissive material must not request reflection");
    items[5].usesRefraction = true;
    items[5].renderMode = mgfx::pbr::RenderMode::Unlit;
    index.rebuild(items);
    ok &= expect(!index.hasPlanarReflectionConsumers(),
                 "unlit water must not request a planar reflection it cannot sample");
    items[5].renderMode = mgfx::pbr::RenderMode::Full;
    items[5].featureFlags &= ~mgfx::pbr::kFeatureFlagPlanarReflection;
    index.rebuild(items);
    ok &= expect(!index.hasRefractionConsumers() && !index.hasPlanarReflectionConsumers(),
                 "surface-only water without a planar request must use fallback");
    for (auto& item : items) item.viewMask = 0u;
    items[0].viewMask = mgfx::kDrawViewMain;
    items[0].renderMode = mgfx::pbr::RenderMode::Unlit;
    items[5].viewMask = mgfx::kDrawViewShadow;
    items[5].renderMode = mgfx::pbr::RenderMode::Full;
    index.rebuild(items);
    ok &= expect(!index.opaqueMayReadClusters() && !index.translucentMayReadClusters(),
                 "unlit and non-main draws must not demand main-view clusters");
    items[0].renderMode = mgfx::pbr::RenderMode::DiffuseOnly;
    index.rebuild(items);
    ok &= expect(!index.opaqueMayReadClusters(), "diffuse-only draws return before cluster lookup");
    items[0].renderMode = mgfx::pbr::RenderMode::ImplicitGBufferInjection;
    index.rebuild(items);
    ok &= expect(!index.opaqueMayReadClusters(), "implicit G-buffer draws have no cluster lookup");
    items[0].renderMode = mgfx::pbr::RenderMode::Full;
    items[5].viewMask = mgfx::kDrawViewMain;
    index.rebuild(items);
    ok &= expect(index.opaqueMayReadClusters() && index.translucentMayReadClusters(),
                 "main full-mode opaque and translucent draws must demand clusters");
    items[0].viewMask = 0u;
    items[5].viewMask = 0u;
    index.rebuild(items);
    ok &= expect(!index.opaqueMayReadClusters() && !index.translucentMayReadClusters(),
                 "cluster demand must reset when a later frame has no readers");
    return ok;
}

bool testShadowBloomAndVolumetricFogUniformPackerSafety() {
    bool ok = true;

    // 1. ShadowUniformPacker must produce finite cascade splits and world-origin
    // texel-snapped cascade matrices whose fractional texel coordinates remain
    // invariant under camera translation.
    const auto nanSplits = mgfx::pbr::computeSafeCascadeSplits(
        -5.0f, std::numeric_limits<float>::quiet_NaN(),
        std::numeric_limits<float>::infinity());
    ok &= expect(mgfx::pbr::isVec3Finite(nanSplits) &&
                 nanSplits.x > 0.0f && nanSplits.y > nanSplits.x && nanSplits.z > nanSplits.y,
                 "computeSafeCascadeSplits must sanitize negative/NaN near/far/lambda inputs");

    mgfx::pbr::LightsBlock lb{};
    lb.activeCount = 1u;
    lb.lights[0].positionKind = mgfx::math::vec4(0.3f, 0.9f, 0.2f, 0.0f);  // Directional
    mgfx::Camera camA{};
    camA.eye = mgfx::math::vec3(0.0f, 1.7f, 0.0f);
    camA.target = mgfx::math::vec3(0.0f, 1.7f, -1.0f);
    camA.up = mgfx::math::vec3(0.0f, 1.0f, 0.0f);
    camA.fovYRad = mgfx::math::radians(75.0f);
    camA.znear = 0.1f;
    camA.zfar = 40.0f;

    mgfx::Camera camB = camA;
    camB.eye += mgfx::math::vec3(0.137f, -0.041f, 0.083f);
    camB.target += mgfx::math::vec3(0.137f, -0.041f, 0.083f);

    bool validA = false;
    bool validB = false;
    constexpr std::uint32_t kMapRes = 1024u;
    const auto cascadesA = mgfx::pbr::computeCascadeLightSpaceMatricesPack(
        &lb, camA, 16.0f / 9.0f, 40.0f, kMapRes, 0.65f, &validA);
    const auto cascadesB = mgfx::pbr::computeCascadeLightSpaceMatricesPack(
        &lb, camB, 16.0f / 9.0f, 40.0f, kMapRes, 0.65f, &validB);
    ok &= expect(validA && validB &&
                 mgfx::pbr::isMat4Finite(cascadesA[0]) &&
                 mgfx::pbr::isMat4Finite(cascadesB[0]),
                 "computeCascadeLightSpaceMatricesPack must produce finite valid matrices");

    // Project a static world point into cascade 0 shadow-map texel space under camA and camB.
    // Because radius is quantized and world origin is snapped to whole texel increments,
    // the texel delta between camA and camB for any static world point must be an exact integer!
    const mgfx::math::vec4 staticWorldPt(1.25f, 0.0f, -2.5f, 1.0f);
    const mgfx::math::vec4 clipA = cascadesA[0] * staticWorldPt;
    const mgfx::math::vec4 clipB = cascadesB[0] * staticWorldPt;
    const mgfx::math::vec2 texelA = (mgfx::math::vec2(clipA) * 0.5f + 0.5f) * static_cast<float>(kMapRes);
    const mgfx::math::vec2 texelB = (mgfx::math::vec2(clipB) * 0.5f + 0.5f) * static_cast<float>(kMapRes);
    const mgfx::math::vec2 deltaTexel = texelB - texelA;
    const mgfx::math::vec2 roundedDelta(std::round(deltaTexel.x), std::round(deltaTexel.y));
    ok &= expect(std::abs(deltaTexel.x - roundedDelta.x) < 1e-2f &&
                 std::abs(deltaTexel.y - roundedDelta.y) < 1e-2f,
                 "world-origin texel snapping must keep static world points at invariant fractional shadow texels under camera translation");

    // 2. BloomUniformPacker must sanitize zero dimensions and NaN threshold/intensity.
    const auto bloomExtract = mgfx::pbr::packBloomExtractPushConstants(
        0u, 0u, std::numeric_limits<float>::quiet_NaN());
    const auto bloomUp = mgfx::pbr::packBloomUpsamplePushConstants(
        1920u, 1080u, std::numeric_limits<float>::infinity());
    ok &= expect(bloomExtract.srcTexelSize == mgfx::math::vec2(1.0f, 1.0f) &&
                 bloomExtract.thresholdKnee == 1.0f &&
                 bloomExtract.passId == mgfx::pbr::kBloomPassExtract &&
                 std::isfinite(bloomUp.intensity) &&
                 bloomUp.passId == mgfx::pbr::kBloomPassUpsample,
                 "BloomUniformPacker must sanitize zero extents and non-finite threshold/intensity inputs");

    // 3. VolumetricFogUniformPacker must compute expected workgroup counts and finite slice depths.
    const auto fogInject = mgfx::pbr::computeVolumetricFogInjectGroups();
    const auto fogAccum = mgfx::pbr::computeVolumetricFogAccumGroups();
    const float fogDepthNan = mgfx::pbr::computeFroxelSliceDepth(
        std::numeric_limits<float>::quiet_NaN(), 0u, -1.0f, -5.0f);
    ok &= expect(fogInject.groupCountX == 40u && fogInject.groupCountY == 23u && fogInject.groupCountZ == 16u &&
                 fogAccum.groupCountX == 20u && fogAccum.groupCountY == 12u && fogAccum.groupCountZ == 1u &&
                 std::isfinite(fogDepthNan) && fogDepthNan > 0.0f,
                 "VolumetricFogUniformPacker must compute workgroup counts for 160x90x64 froxels and sanitize NaN slice depths");
    return ok;
}

bool testTAAAutoExposureAndOptionalPassDivisorSafety() {
    bool ok = true;

    // 1. TAAUniformPacker must sanitize NaN/Inf/FP16-overflowing HDR samples and off-screen blend UVs.
    const auto sanitizedColor = mgfx::pbr::sanitizeTAAColorSample(mgfx::math::vec3(
        std::numeric_limits<float>::quiet_NaN(), -5.0f, 100000.0f));
    ok &= expect(sanitizedColor.x == 0.0f &&
                 sanitizedColor.y == 0.0f &&
                 sanitizedColor.z == mgfx::pbr::kMaxTAAChannelRadiance,
                 "sanitizeTAAColorSample must clamp negative/NaN channels to 0 and cap at FP16 max 65504");
    ok &= expect(mgfx::pbr::computeTAAHistoryBlendFactor(0.5f, 0.5f) == mgfx::pbr::kDefaultTAAHistoryBlend &&
                 mgfx::pbr::computeTAAHistoryBlendFactor(-0.1f, 0.5f) == 0.0f &&
                 mgfx::pbr::computeTAAHistoryBlendFactor(std::numeric_limits<float>::quiet_NaN(), 0.5f) == 0.0f,
                 "computeTAAHistoryBlendFactor must reject out-of-bounds or NaN history UVs");

    // 2. AutoExposureUniformPacker must guard against maxLogLum <= minLogLum, NaN bounds, and negative/spike dt.
    const auto aeInverted = mgfx::pbr::packAutoExposurePushConstants(4.0f, 4.0f, -1.0f);
    const auto aeNan = mgfx::pbr::packAutoExposurePushConstants(
        std::numeric_limits<float>::quiet_NaN(), 4.0f, 10.0f);
    ok &= expect(std::isfinite(aeInverted.inverseLogLumRange) &&
                 aeInverted.inverseLogLumRange > 0.0f &&
                 aeInverted.timeDelta == 0.0f &&
                 std::isfinite(aeNan.minLogLum) &&
                 std::isfinite(aeNan.inverseLogLumRange) &&
                 aeNan.timeDelta == mgfx::pbr::kMaxAdaptationTimeDelta,
                 "packAutoExposurePushConstants must prevent divide-by-zero on degenerate logLum windows and clamp dt");

    // 3. SceneOptionalPassPolicy sets the contact-shadow resolution by tier.
    auto highWithContact = mgfx::RenderQuality::high();
    highWithContact.contactShadowsEnabled = true;
    const auto highPlan = mgfx::resolveSceneOptionalPassPlan(highWithContact);
    const auto ultraPlan = mgfx::resolveSceneOptionalPassPlan(mgfx::RenderQuality::ultra());
    ok &= expect(highPlan.contactShadowsResolutionDivisor == 2u &&
                 ultraPlan.contactShadowsResolutionDivisor == 1u,
                 "SceneOptionalPassPolicy must assign 2x half-res divisor on High and 1x full-res on Ultra");
    mgfx::RenderQuality requested{};
    requested.antialiasingTAA = true; // normals already exist before the SSR request
    mgfx::RenderOwnershipSnapshot ownership{};
    ownership.postProcess = mgfx::resolvePostProcessOwnership(requested);
    ownership.attachments = mgfx::resolvePresentationAttachmentPlan(requested);
    requested.screenSpaceReflectionsEnabled = true;
    ok &= expect(mgfx::resolvePresentationAttachmentPlan(requested).normalGBuffer &&
                 mgfx::resolveRenderOwnershipDrift(requested, ownership).screenSpaceReflections,
                 "SSR changes must be detected even when normals are already owned");
    return ok;
}

bool testSlices30To35PackersAndCullingSafety() {
    bool ok = true;

    // 1. HZBUniformPacker: mip chain dimensions, mip count, and dispatch plan.
    ok &= expect(mgfx::pbr::computeHZBMipCount(1920u, 1080u) == 11u &&
                 mgfx::pbr::computeHZBMipCount(0u, 0u) == 1u,
                 "computeHZBMipCount must return full power-of-two chain count and clamp 0x0 to 1");
    const auto hzbMip1 = mgfx::pbr::computeHZBMipDispatch(1920u, 1080u, 1u);
    ok &= expect(hzbMip1.width == 960u && hzbMip1.height == 540u &&
                 hzbMip1.groupsX == 60u && hzbMip1.groupsY == 34u &&
                 std::abs(hzbMip1.constants.invOutResolution.x - (1.0f / 960.0f)) < 1e-6f,
                 "computeHZBMipDispatch must compute half-res mip 1 dimensions, 16x16 groups, and reciprocal texel size");

    // 2. FrameDrawIndex worldBounds pre-transformation and pre-transformed isShadowCasterWithinFrustum overload.
    mgfx::Drawable::Item item{};
    item.mesh = reinterpret_cast<const mgfx::vk::Mesh*>(std::uintptr_t{0x1000});
    item.material = 1u;
    item.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(1.0f, 2.0f, 3.0f), 1.5f};
    item.groupModel = glm::translate(mgfx::math::mat4(1.0f), mgfx::math::vec3(10.0f, -5.0f, 4.0f));
    std::vector<mgfx::Drawable::Item> items{item};
    mgfx::FrameDrawIndex index;
    index.rebuild(items);
    const auto earlyBucket = index.opaqueIndices(
        mgfx::OpaqueDrawPhase::Early,
        mgfx::FrameDrawIndex::OpaqueBucket::CoreSingleFull);
    ok &= expect(earlyBucket.size() == 1u,
                 "FrameDrawIndex must index submitted lit opaque item");
    const auto& indexedItem = items[earlyBucket[0]];
    ok &= expect(glm::length(indexedItem.worldBounds.center - mgfx::math::vec3(11.0f, -3.0f, 7.0f)) < 1e-4f &&
                 std::abs(indexedItem.worldBounds.radius - 1.5f) < 1e-4f,
                 "FrameDrawIndex::rebuild must populate pre-transformed worldBounds once per frame");

    const mgfx::math::mat4 orthoProj = glm::ortho(-20.0f, 20.0f, -20.0f, 20.0f, -20.0f, 20.0f);
    mgfx::math::vec4 planes[mgfx::pbr::kNumFrustumClipPlanes]{};
    mgfx::pbr::extractFrustumClipPlanes(orthoProj, planes);
    ok &= expect(mgfx::pbr::isShadowCasterWithinFrustum(
                     indexedItem.worldBounds, true, false, false, planes),
                 "pre-transformed worldBounds overload of isShadowCasterWithinFrustum must accept inside sphere");

    // 3. ScreenSpaceRaymarchPacker: resolution divisor sanitization, target extent, and SSSR push constants.
    const auto ssrExtent = mgfx::pbr::computeRaymarchTargetExtent(1920u, 1080u, 2u);
    const auto ssrHalf = mgfx::pbr::packSSSRPushConstants(ssrExtent.width, ssrExtent.height, 2u);
    const auto ssrGroups = mgfx::pbr::computeRaymarchDispatchGroups(
        ssrHalf.dispatchWidth, ssrHalf.dispatchHeight);
    ok &= expect(ssrHalf.dispatchWidth == 960u && ssrHalf.dispatchHeight == 540u &&
                 ssrHalf.resolutionDivisor == 2u &&
                 ssrGroups.groupsX == 120u && ssrGroups.groupsY == 68u &&
                 mgfx::pbr::sanitizeRaymarchResolutionDivisor(99u) == 4u &&
                 mgfx::pbr::sanitizeRaymarchResolutionDivisor(0u) == 1u,
                 "ScreenSpaceRaymarchPacker must clamp divisors to [1, 4] and compute half-res extents and 8x8 groups");

    // 4. VolumetricFogUniformPacker exponential recurrence ratio & BloomMipChainPlan.
    const float fogRatio = mgfx::pbr::computeFroxelSliceDepthRatio();
    ok &= expect(std::isfinite(fogRatio) && fogRatio > 1.0f &&
                 std::abs(std::pow(fogRatio, 64.0f) - (mgfx::pbr::kVolumetricFogDefaultZFar / mgfx::pbr::kVolumetricFogDefaultZNear)) < 1e-1f,
                 "computeFroxelSliceDepthRatio must satisfy ratio^64 == Z_FAR / Z_NEAR");
    const auto bloomPlan = mgfx::pbr::computeBloomMipChainPlan(1920u, 1080u);
    ok &= expect(bloomPlan.mipCount == mgfx::pbr::kMaxBloomMips &&
                 bloomPlan.mips[0].width == 960u && bloomPlan.mips[0].height == 540u &&
                 bloomPlan.mips[5].width == 30u && bloomPlan.mips[5].height == 16u,
                 "computeBloomMipChainPlan must precompute all 6 mip extents");

    // 5. MotionBlurUniformPacker and SkinningUniformPacker.
    const auto mbNan = mgfx::pbr::packMotionBlurPushConstants(std::numeric_limits<float>::quiet_NaN(), true);
    const auto mbClamped = mgfx::pbr::packMotionBlurPushConstants(12.0f, true);
    const auto vrsTiles = mgfx::pbr::computeVRSTileExtent(1920u, 1080u);
    const auto vrsGroups = mgfx::pbr::computeVRSDispatchGroups(vrsTiles.width, vrsTiles.height);
    ok &= expect(mbNan.strength == 0.0f && mbClamped.strength == 4.0f &&
                 vrsTiles.width == 120u && vrsTiles.height == 68u &&
                 vrsGroups.groupsX == 15u && vrsGroups.groupsY == 9u,
                 "MotionBlurUniformPacker must sanitize NaN/excessive strength and compute 16x16 VRS tile extents");
    const auto skinPc = mgfx::pbr::packSkinningPushConstants(512u, 16u, 100u, 200u);
    ok &= expect(skinPc.vertexCount == 512u &&
                 mgfx::pbr::computeSkinningDispatchGroups(512u) == 2u &&
                 mgfx::pbr::computeSkinningDispatchGroups(0u) == 0u,
                 "SkinningUniformPacker must compute 256-thread workgroup counts and return 0 for empty vertex count");

    // 6. computeViewSpaceZ and isSphereWithinFrustum (Slice 41).
    const mgfx::math::mat4 viewMat = glm::translate(mgfx::math::mat4(1.0f), mgfx::math::vec3(1.0f, 2.0f, -6.0f));
    const mgfx::math::vec3 samplePt(3.25f, -1.75f, -2.5f);
    const float expectedViewZ = (viewMat * mgfx::math::vec4(samplePt, 1.0f)).z;
    const float fastViewZ = mgfx::pbr::computeViewSpaceZ(viewMat, samplePt);
    ok &= expect(std::abs(fastViewZ - expectedViewZ) < 1e-5f &&
                 mgfx::pbr::isSphereWithinFrustum(indexedItem.worldBounds, true, false, false, planes) &&
                 mgfx::pbr::isSphereWithinFrustum(indexedItem.worldBounds, true, false, false, nullptr),
                 "computeViewSpaceZ must match (view * vec4(pos, 1)).z and isSphereWithinFrustum must accept inside spheres");

    // 7. 3-state classifySphereFrustum, BucketBoundsBuilder, and FrameDrawIndex bucket bounds (Slice 46).
    const mgfx::math::BoundingSphere insideSphere{mgfx::math::vec3(0.0f, 0.0f, 0.0f), 2.0f};
    const mgfx::math::BoundingSphere straddlingSphere{mgfx::math::vec3(19.5f, 0.0f, 0.0f), 2.0f};
    const mgfx::math::BoundingSphere outsideSphere{mgfx::math::vec3(50.0f, 0.0f, 0.0f), 2.0f};
    ok &= expect(mgfx::pbr::classifySphereFrustum(insideSphere, planes) == mgfx::pbr::FrustumCullResult::Inside &&
                 mgfx::pbr::classifySphereFrustum(straddlingSphere, planes) == mgfx::pbr::FrustumCullResult::Intersecting &&
                 mgfx::pbr::classifySphereFrustum(outsideSphere, planes) == mgfx::pbr::FrustumCullResult::Outside,
                 "classifySphereFrustum must distinguish Inside, Intersecting, and Outside spheres");

    const auto& shadowBucketSummary =
        index.shadowBucketBounds(mgfx::FrameDrawIndex::ShadowBucket::FullSingleOpaque);
    ok &= expect(shadowBucketSummary.allItemsCullable &&
                 shadowBucketSummary.hasCullableItems &&
                 mgfx::pbr::classifyBucketFrustum(shadowBucketSummary, planes) == mgfx::pbr::FrustumCullResult::Inside,
                 "FrameDrawIndex must build cullable bucket bounds that classify as Inside when enclosed in frustum");

    mgfx::pbr::BucketBoundsBuilder uncullableBuilder{};
    uncullableBuilder.add(insideSphere, false, false, false);
    const auto uncullableSummary = uncullableBuilder.finalize();
    ok &= expect(!uncullableSummary.allItemsCullable &&
                 mgfx::pbr::classifyBucketFrustum(uncullableSummary, planes) == mgfx::pbr::FrustumCullResult::Intersecting,
                 "BucketBoundsBuilder with uncullable item must force Intersecting fallback");

    // 8. Translucent bucket enclosing world bounds in FrameDrawIndex (Slice 51).
    mgfx::Drawable::Item transItem = item;
    transItem.translucent = true;
    std::vector<mgfx::Drawable::Item> transItems{transItem};
    mgfx::FrameDrawIndex transIndex;
    transIndex.rebuild(transItems);
    const auto& transSummary = transIndex.translucentBucketBounds();
    ok &= expect(transSummary.allItemsCullable &&
                 transSummary.hasCullableItems &&
                 mgfx::pbr::classifyBucketFrustum(transSummary, planes) == mgfx::pbr::FrustumCullResult::Inside,
                 "FrameDrawIndex must build cullable translucentBucketBounds that classify as Inside when enclosed in frustum");

    // 9. Single-matrix extractFrustumClipPlanes(viewProj, outPlanes) equivalence (Slice 57).
    mgfx::math::vec4 planesTwoMat[mgfx::pbr::kNumFrustumClipPlanes]{};
    mgfx::math::vec4 planesOneMat[mgfx::pbr::kNumFrustumClipPlanes]{};
    mgfx::pbr::extractFrustumClipPlanes(orthoProj, viewMat, planesTwoMat);
    mgfx::pbr::extractFrustumClipPlanes(orthoProj * viewMat, planesOneMat);
    bool planesMatch = true;
    for (std::uint32_t i = 0; i < mgfx::pbr::kNumFrustumClipPlanes; ++i) {
        if (glm::length(planesTwoMat[i] - planesOneMat[i]) > 1e-6f) {
            planesMatch = false;
        }
    }
    ok &= expect(planesMatch,
                 "single-matrix extractFrustumClipPlanes(viewProj, outPlanes) must match extractFrustumClipPlanes(proj, view, outPlanes)");

    // 10. Unified assignShadowAtlasTilesPack single-pass matrix + areaUp.w tile assignment (Slice 63).
    mgfx::pbr::LightSourceRegistry shadowReg{};
    shadowReg.slots[0].kind = mgfx::pbr::LightKind::Directional;
    shadowReg.slots[0].positionOrDirection = mgfx::math::vec3(0.0f, -1.0f, 0.0f);
    shadowReg.slots[0].castsShadow = true;
    shadowReg.slots[1].kind = mgfx::pbr::LightKind::Point;
    shadowReg.slots[1].positionOrDirection = mgfx::math::vec3(1.0f, 2.0f, 3.0f);
    shadowReg.slots[1].castsShadow = true;  // Point light is not admitted to the 4-tile directional/spot atlas
    shadowReg.slots[2].kind = mgfx::pbr::LightKind::Spot;
    shadowReg.slots[2].positionOrDirection = mgfx::math::vec3(0.0f, 5.0f, 0.0f);
    shadowReg.slots[2].spotDirection = mgfx::math::vec3(0.0f, -1.0f, 0.0f);
    shadowReg.slots[2].castsShadow = true;
    const std::uint32_t regSpan = shadowReg.occupiedSpan();
    mgfx::pbr::LightsBlock packedLb{};
    shadowReg.packSpanInto(packedLb.lights, regSpan);
    std::array<mgfx::math::mat4, mgfx::pbr::kMaxShadowedLights> tileMats{};
    const std::uint32_t tileCount = mgfx::pbr::assignShadowAtlasTilesPack(
        shadowReg, regSpan, 25.0f, 15.0f, 0.1f, 50.0f, tileMats, packedLb.lights);
    ok &= expect(regSpan == 3u &&
                 tileCount == 2u &&
                 packedLb.lights[0].areaUp.w == 0.0f &&
                 packedLb.lights[1].areaUp.w == mgfx::pbr::kInvalidShadowAtlasIndexF &&
                 packedLb.lights[2].areaUp.w == 1.0f,
                 "assignShadowAtlasTilesPack must assign sequential tile indices only to admitted directional/spot shadow casters in a single pass");

    // 11. Unified resolveFirstDirectionalSun and resolveFirstDirectionalSunFromBlock (Slice 67).
    mgfx::pbr::LightSourceRegistry sunReg{};
    sunReg.slots[0].kind = mgfx::pbr::LightKind::Directional;
    sunReg.slots[0].positionOrDirection = mgfx::math::vec3(0.0f);  // Degenerate zero-length directional -> must skip
    sunReg.slots[0].color = mgfx::math::vec3(1.0f);
    sunReg.slots[0].radiance = 5.0f;
    sunReg.slots[1].kind = mgfx::pbr::LightKind::Directional;
    sunReg.slots[1].positionOrDirection = mgfx::math::vec3(0.0f, -2.0f, 0.0f);
    sunReg.slots[1].color = mgfx::math::vec3(1.0f, 0.5f, 0.25f);
    sunReg.slots[1].radiance = 4.0f;
    const auto sunInfo = mgfx::pbr::resolveFirstDirectionalSun(sunReg);
    ok &= expect(sunInfo.found &&
                 glm::length(sunInfo.dirToSun - mgfx::math::vec3(0.0f, 1.0f, 0.0f)) < 1e-6f &&
                 glm::length(sunInfo.preMultipliedColor - mgfx::math::vec3(4.0f, 2.0f, 1.0f)) < 1e-6f,
                 "resolveFirstDirectionalSun must skip degenerate zero-length directional lights and resolve negated dirToSun + preMultipliedColor");

    packedLb.activeCount = regSpan;
    mgfx::math::vec3 blockSunDir(0.0f);
    const bool foundBlockSun = mgfx::pbr::resolveFirstDirectionalSunFromBlock(&packedLb, blockSunDir);
    ok &= expect(foundBlockSun &&
                 glm::length(blockSunDir - mgfx::math::vec3(0.0f, 1.0f, 0.0f)) < 1e-6f,
                 "resolveFirstDirectionalSunFromBlock must resolve the first directional light to-sun direction from a packed LightsBlock");

    // 12. Monotonic revision tracking in JointMatrixArena (Slice 70).
    auto jointArena = std::make_shared<mgfx::scene::JointMatrixArena>(16u, 4u);
    const std::uint64_t revInitial = jointArena->revision();
    std::array<mgfx::math::mat4, 2> jointsA{mgfx::math::mat4(1.0f), mgfx::math::mat4(2.0f)};
    auto leaseA = jointArena->allocate(jointsA);
    const std::uint64_t revAfterAlloc = jointArena->revision();
    jointArena->update(leaseA.offset(), leaseA.count(), jointsA);
    const std::uint64_t revAfterNoOpUpdate = jointArena->revision();
    jointsA[1] = mgfx::math::mat4(3.0f);
    jointArena->update(leaseA.offset(), leaseA.count(), jointsA);
    const std::uint64_t revAfterMutatingUpdate = jointArena->revision();
    leaseA.reset();
    const std::uint64_t revAfterTailRelease = jointArena->revision();
    ok &= expect(revAfterAlloc > revInitial &&
                 revAfterNoOpUpdate == revAfterAlloc &&
                 revAfterMutatingUpdate > revAfterNoOpUpdate &&
                 revAfterTailRelease > revAfterMutatingUpdate,
                 "JointMatrixArena::revision() must advance on allocate/mutating-update/tail-release and stay unchanged on identical matrix updates");

    // 13. Analytical SE(3) rigid-body inverse in resolveXrViewMatrices (Slice 74).
    const float xrFov[4] = {-0.8f, 0.8f, 0.75f, -0.75f};
    const mgfx::math::quat rawRot = glm::normalize(mgfx::math::quat(0.85f, -0.15f, 0.45f, 0.22f));
    const float xrOrient[4] = {rawRot.x, rawRot.y, rawRot.z, rawRot.w};
    const float xrPos[3] = {1.25f, 1.68f, -2.40f};
    const auto xrResolved = mgfx::pbr::resolveXrPoseViewMatrices(xrFov, xrOrient, xrPos, 0.05f, 100.0f);
    const mgfx::math::mat4 worldFromEye =
        glm::translate(mgfx::math::mat4(1.0f), mgfx::math::vec3(xrPos[0], xrPos[1], xrPos[2])) *
        glm::mat4_cast(rawRot);
    const mgfx::math::mat4 prod = xrResolved.view * worldFromEye;
    float maxIdentityErr = 0.0f;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            const float expected = (col == row) ? 1.0f : 0.0f;
            maxIdentityErr = std::max(maxIdentityErr, std::abs(prod[col][row] - expected));
        }
    }
    ok &= expect(maxIdentityErr < 1e-5f,
                 "resolveXrViewMatrices analytical SE(3) rigid-body inverse must satisfy view * worldFromEye == I within 1e-5");

    // 14. Precomputed Gribb-Hartmann frustum clip planes in packCullingPushConstants (Slice 75).
    mgfx::math::vec4 prePlanes[mgfx::pbr::kNumFrustumClipPlanes]{};
    mgfx::pbr::extractFrustumClipPlanes(xrResolved.viewProjection, prePlanes);
    const auto pcFromMatrices = mgfx::pbr::packCullingPushConstants({
        .view = xrResolved.view,
        .proj = xrResolved.projection,
        .drawCount = 64u,
        .cullMode = 1u,
    });
    const auto pcFromPrecomputed = mgfx::pbr::packCullingPushConstants({
        .view = xrResolved.view,
        .proj = xrResolved.projection,
        .drawCount = 64u,
        .cullMode = 1u,
        .precomputedClipPlanes = prePlanes,
    });
    float maxPlaneDiff = 0.0f;
    for (std::uint32_t i = 0; i < mgfx::pbr::kNumFrustumClipPlanes; ++i) {
        maxPlaneDiff = std::max(maxPlaneDiff, glm::length(pcFromMatrices.clipPlanes[i] - pcFromPrecomputed.clipPlanes[i]));
    }
    prePlanes[2] = mgfx::math::vec4(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 1.0f);
    const auto pcSanitized = mgfx::pbr::packCullingPushConstants({
        .view = xrResolved.view,
        .proj = xrResolved.projection,
        .drawCount = 64u,
        .cullMode = 1u,
        .precomputedClipPlanes = prePlanes,
    });
    ok &= expect(maxPlaneDiff < 1e-6f &&
                 pcSanitized.clipPlanes[2] == mgfx::math::vec4(0.0f, 0.0f, 0.0f, 1.0f),
                 "packCullingPushConstants must reuse finite precomputedClipPlanes bit-identically and fail closed on non-finite planes");

    // 15. Conservative foliage wind-sway bounds envelope and stereo/asymmetric XR shadow camera fitting (Slice 76).
    const mgfx::math::BoundingSphere localFoliageSphere{mgfx::math::vec3(0.0f, 1.5f, 0.0f), 0.5f};
    const mgfx::math::mat4 scaledFoliageTransform =
        glm::scale(mgfx::math::mat4(1.0f), mgfx::math::vec3(0.5f, 0.5f, 0.5f));
    const auto staticSphere = mgfx::math::transformBoundingSphereWithWindSway(
        localFoliageSphere, scaledFoliageTransform, false);
    const auto swayedSphere = mgfx::math::transformBoundingSphereWithWindSway(
        localFoliageSphere, scaledFoliageTransform, true,
        mgfx::math::kMaxAdmittedWindSpeed, mgfx::math::FoliageWindMode::SwayOnly);
    const float expectedWindMargin =
        mgfx::math::kFoliageWindTotalDisplacementScale * 2.0f * mgfx::math::kMaxAdmittedWindSpeed;
    ok &= expect(std::abs(staticSphere.radius - 0.25f) < 1e-6f &&
                 std::abs((swayedSphere.radius - staticSphere.radius) - expectedWindMargin) < 1e-5f,
                 "plain sway must add the outward-rounded 0.12 * positive local height * admitted speed envelope");
    const auto gustSphere = mgfx::math::transformBoundingSphereWithWindSway(
        localFoliageSphere, scaledFoliageTransform, true);
    ok &= expect(gustSphere.radius - staticSphere.radius >=
                     0.335f * 2.0f * mgfx::math::kMaxAdmittedWindSpeed,
                 "default wind bounds must include maximum admitted gust amplitude and lean");

    mgfx::pbr::ViewPackerFrameInput extremeWindInput{};
    extremeWindInput.weather.windDir = mgfx::math::vec3(3.0f, 0.0f, 4.0f);
    extremeWindInput.weather.windSpeed = 50.0f;
    const auto extremeWindVb = mgfx::pbr::packViewUniformBlock({}, extremeWindInput);
    const float packedWindSpeed = glm::length(mgfx::math::vec3(extremeWindVb.windParams));
    ok &= expect(std::abs(packedWindSpeed - mgfx::math::kMaxAdmittedWindSpeed) < 1e-4f,
                 "packViewUniformBlock must clamp packed windParams.xyz magnitude to math::kMaxAdmittedWindSpeed so GPU vertex sway stays within host culling bounds");

    const float questLeftFov[4] = {
        -mgfx::math::radians(55.0f), mgfx::math::radians(45.0f),
         mgfx::math::radians(48.0f), -mgfx::math::radians(48.0f)};
    const float questRightFov[4] = {
        -mgfx::math::radians(45.0f), mgfx::math::radians(55.0f),
         mgfx::math::radians(48.0f), -mgfx::math::radians(48.0f)};
    const float identQuat[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    const float leftEyePos[3] = {-0.032f, 1.65f, 0.0f};
    const float rightEyePos[3] = {0.032f, 1.65f, 0.0f};
    mgfx::Camera baseShadowCam{};
    baseShadowCam.znear = 0.1f;
    baseShadowCam.zfar = 65.0f;
    float singleEyeShadowAspect = 0.9348f;
    const auto singleEyeShadowCam = mgfx::pbr::resolveXrPoseShadowCamera(
        baseShadowCam, questLeftFov, identQuat, leftEyePos, 0.9348f, &singleEyeShadowAspect);
    float stereoShadowAspect = 0.9348f;
    const auto stereoShadowCam = mgfx::pbr::resolveXrStereoShadowCamera(
        baseShadowCam,
        questLeftFov, identQuat, leftEyePos,
        questRightFov, identQuat, rightEyePos,
        0.9348f, &stereoShadowAspect);
    ok &= expect(singleEyeShadowAspect > 1.25f &&
                 stereoShadowAspect > singleEyeShadowAspect &&
                 std::abs(stereoShadowCam.eye.x) < 1e-6f &&
                 std::abs(stereoShadowCam.eye.y - singleEyeShadowCam.eye.y) < 1e-6f,
                 "resolveXrPoseShadowCamera and resolveXrStereoShadowCamera must widen shadow aspect for asymmetric horizontal FOV and center stereo eye midpoint with IPD margin");

    const std::string engineSceneSrc = loadSource("src/Engine_Scene.cpp");
    const std::string staticBatchZonerSrc = loadSource("src/scene_adopt/StaticBatchZoner.cpp");
    const std::string drawQueueSrc = loadSource("src/DrawQueue.cpp");
    const std::string viewOrchestratorSrc = loadSource("src/ViewOrchestrator.cpp");
    ok &= expect(engineSceneSrc.find("scene_adopt::buildObjectsAndStaticBatches") != std::string::npos &&
                 staticBatchZonerSrc.find("transformBoundingSphereWithWindSway") != std::string::npos &&
                 drawQueueSrc.find("transformBoundingSphereWithWindSway") != std::string::npos &&
                 viewOrchestratorSrc.find("resolveXrStereoShadowCamera") != std::string::npos,
                 "Engine_Scene.cpp, StaticBatchZoner.cpp, DrawQueue.cpp, and ViewOrchestrator.cpp must route wind-swayed bounds and stereo XR shadow cascades through Slice 76 helpers");

    // 16. Stage-1 authored secondary directional fill light admission & exact fp32 integer packing (Slice 78).
    sunReg.slots[2].kind = mgfx::pbr::LightKind::Directional;
    sunReg.slots[2].positionOrDirection = mgfx::math::vec3(-0.42f, -0.72f, 0.55f);
    sunReg.slots[2].color = mgfx::math::vec3(0.63f, 0.76f, 0.79f);
    sunReg.slots[2].radiance = 1.25f;
    const auto fillInfo = mgfx::pbr::resolveSecondDirectionalFill(sunReg);
    const mgfx::math::vec3 expectedFillDir = -glm::normalize(mgfx::math::vec3(-0.42f, -0.72f, 0.55f));
    const mgfx::math::vec3 expectedFillCol = mgfx::math::vec3(0.63f, 0.76f, 0.79f) * 1.25f;
    ok &= expect(fillInfo.found &&
                 glm::length(fillInfo.dirToSun - expectedFillDir) < 1e-6f &&
                 glm::length(fillInfo.preMultipliedColor - expectedFillCol) < 1e-6f,
                 "resolveSecondDirectionalFill must skip degenerate and key directional slots and resolve the second directional light");

    mgfx::pbr::ViewPackerFrameInput fillInput{};
    fillInput.secondDirToLight = fillInfo.dirToSun;
    fillInput.secondDirColor = fillInfo.preMultipliedColor;
    fillInput.hasSecondDir = true;
    const auto fillVb = mgfx::pbr::packViewUniformBlock({}, fillInput);
    const auto unpackedDir = mgfx::pbr::unpackStage1FillDirection(fillVb.shadowAtlasParams.z);
    const auto unpackedCol = mgfx::pbr::unpackStage1FillColor(fillVb.shadowAtlasParams.w);
    const auto studioFallbackVb = mgfx::pbr::packViewUniformBlock({}, {});
    ok &= expect(studioFallbackVb.shadowAtlasParams.z == 0.0f &&
                 studioFallbackVb.shadowAtlasParams.w == 0.0f &&
                 fillVb.shadowAtlasParams.w >= 1.0f &&
                 glm::dot(unpackedDir, expectedFillDir) > 0.9999f &&
                 glm::length(unpackedCol - expectedFillCol) < 0.025f,
                 "packViewUniformBlock must pack/unpack authored secondary directional fill into shadowAtlasParams.zw with < 0.01 deg angular error and zero studio sentinel when absent");

    const std::string meshFragSrc = loadSource("shaders/mesh.frag");
    const std::string meshStage1Glsl = loadSource("shaders/lib/mesh_stage1_studio.glsl");
    const std::string engineSrc = loadSource("src/Engine.cpp");
    ok &= expect(meshFragSrc.find("#include \"lib/mesh_stage1_studio.glsl\"") != std::string::npos &&
                 meshStage1Glsl.find("decodeStage1FillDirection(view.shadowAtlasParams.z)") != std::string::npos &&
                 meshStage1Glsl.find("decodeStage1FillColor(view.shadowAtlasParams.w)") != std::string::npos &&
                 meshStage1Glsl.find("step(0.5, view.shadowAtlasParams.w)") != std::string::npos &&
                 engineSrc.find("resolveSecondDirectionalFill(") != std::string::npos,
                 "mesh.frag/mesh_stage1_studio.glsl and Engine.cpp must wire branchless Stage-1 authored secondary directional fill admission via shadowAtlasParams.zw");

    // 17. Shared VkPipelineLayout state continuity & analytical SE(3) camera-to-world shadow matrix (Slice 79).
    const mgfx::math::mat4 camToWorld = mgfx::pbr::resolveCameraToWorldMatrix(stereoShadowCam);
    const mgfx::math::mat4 refInvView = mgfx::pbr::safeInverseMat4OrIdentity(
        mgfx::pbr::resolveCameraViewMatrices(stereoShadowCam, 1.0f).view);
    float maxCamToWorldDiff = 0.0f;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            maxCamToWorldDiff = std::max(
                maxCamToWorldDiff, std::abs(camToWorld[col][row] - refInvView[col][row]));
        }
    }
    ok &= expect(maxCamToWorldDiff < 1e-5f,
                 "resolveCameraToWorldMatrix must match the SE(3) inverse of lookAt(cam) within 1e-5 without 4x4 cofactor inversion");

    const std::string meshPassSrc = loadSource("src/MeshPass.cpp");
    const std::string shadowPassSrc = loadSource("src/ShadowPass.cpp");
    ok &= expect(meshPassSrc.find("m_sharedPipelineLayout = vk::createPipelineLayout(") != std::string::npos &&
                 meshPassSrc.find("bindingState.viewSet != viewSet") != std::string::npos &&
                 shadowPassSrc.find("m_opaquePipelineLayout = vk::createPipelineLayout(") != std::string::npos &&
                 shadowPassSrc.find("m_maskedPipelineLayout = vk::createPipelineLayout(") != std::string::npos &&
                 shadowPassSrc.find("m_cascadeFrustumPlanes[matrixIdx].data()") != std::string::npos,
                 "MeshPass.cpp and ShadowPass.cpp must share VkPipelineLayouts across pipeline families, deduplicate viewSet binds via DrawBindingState, and precompute shadow frustum planes");

    // 18. Bloom shared layout and descriptor continuity, plus coverage semantics.
    // Post native ownership is covered by test_post_pipeline_owner.
    const std::string bloomPassSrc = loadSource("src/BloomPass.cpp");
    const std::string sceneCoverageGlsl = loadSource("shaders/lib/scene_coverage.glsl");
    const std::string meshMatEvalGlsl = loadSource("shaders/lib/mesh_material_eval.glsl");
    const std::string shadowFragSrc = loadSource("shaders/shadow.frag");
    ok &= expect(bloomPassSrc.find("m_pipelineLayout = vk::createPipelineLayout(") != std::string::npos &&
                 bloomPassSrc.find("pci.sharedLayout       = m_pipelineLayout;") != std::string::npos &&
                 bloomPassSrc.find("if (boundSrcSet != srcSet)") != std::string::npos &&
                 sceneCoverageGlsl.find("resolveMipCompensatedAlphaCutoff(float alphaCutoff, vec2 uv)") != std::string::npos &&
                 meshFragSrc.find("#include \"lib/mesh_material_eval.glsl\"") != std::string::npos &&
                 meshMatEvalGlsl.find("resolveMipCompensatedAlphaCutoff(alphaCutoff, s.uv)") != std::string::npos &&
                 meshMatEvalGlsl.find("s.N = s.Ng;") != std::string::npos &&
                 meshMatEvalGlsl.find("safeNormalizeOr(Ng, Ng)") == std::string::npos &&
                 meshMatEvalGlsl.find("safeNormalizeOr(s.Ng, s.Ng)") == std::string::npos &&
                 shadowFragSrc.find("resolveMipCompensatedAlphaCutoff(alphaCutoff, vUV)") != std::string::npos,
                 "BloomPass must share its layout and deduplicate source binds; mesh/shadow must preserve mip-compensated cutout and geometric normals");

    // 19. Isolated depth-replacing implicit draws, late cutouts and AGX_Full.
    const std::string tonemapGlsl = loadSource("shaders/lib/tonemap.glsl");
    const std::string implicitGbuffer = loadSource("shaders/implicit_gbuffer.frag");
    const std::string maskGuard = "#if MGFX_MESH_ALPHA_MASK\n    if (alphaCutoff";
    const auto firstMaskGuard = meshMatEvalGlsl.find(maskGuard);
    ok &= expect(meshFragSrc.find("gl_FragDepth =") == std::string::npos &&
                 implicitGbuffer.find("gl_FragDepth =") != std::string::npos &&
                 meshFragSrc.find("#if !MGFX_MESH_ALPHA_MASK\nlayout(early_fragment_tests) in;") != std::string::npos &&
                 firstMaskGuard != std::string::npos &&
                 meshMatEvalGlsl.find(maskGuard, firstMaskGuard + maskGuard.size()) != std::string::npos &&
                 tonemapGlsl.find("vec3 tonemapAGXFull(vec3 c)") != std::string::npos &&
                 tonemapGlsl.find("case 6: return tonemapPBRNeutral(c);") != std::string::npos &&
                 tonemapGlsl.find("case 7: return tonemapAGXPunchy(c);") != std::string::npos &&
                 tonemapGlsl.find("case 8: return tonemapAGXFull(c);") != std::string::npos,
                 "surface variants must segregate masked discards and implicit depth; tonemap.glsl must dispatch IDs 6, 7 and 8 to their named curves");

    const mgfx::math::vec3 neonCyanHdr(0.1f, 8.0f, 12.0f);
    const mgfx::math::vec3 agxFull = mgfx::pbr::toneMap(neonCyanHdr, mgfx::pbr::TonemapCurve::AGX_Full);
    ok &= expect(mgfx::pbr::kTonemapCurveCount == 9 &&
                 agxFull.x >= 0.0f && agxFull.x <= 1.0f &&
                 agxFull.y >= 0.0f && agxFull.y <= 1.0f &&
                 agxFull.z >= 0.0f && agxFull.z <= 1.0f &&
                 agxFull.z > agxFull.x,
                 "TonemapCurve::AGX_Full (ID 8) must map saturated HDR highlights into [0,1] while preserving dominant hue");

    mgfx::Drawable::Item majorNear{};
    majorNear.material = 3u;
    majorNear.worldBoundsValid = true;
    majorNear.worldBounds = {mgfx::math::vec3(0.0f, 0.0f, -4.0f), 3.0f};
    mgfx::Drawable::Item minorFar{};
    minorFar.material = 1u;
    minorFar.worldBoundsValid = true;
    minorFar.worldBounds = {mgfx::math::vec3(0.0f, 0.0f, -10.0f), 0.5f};
    const std::uint64_t keyCoreMajor = mgfx::FrameDrawIndex::computeOpaqueSortKey(
        majorNear, mgfx::OpaqueBucket::CoreSingleFull, mgfx::math::vec3(0.0f), 0u);
    const std::uint64_t keyCoreMinor = mgfx::FrameDrawIndex::computeOpaqueSortKey(
        minorFar, mgfx::OpaqueBucket::CoreSingleFull, mgfx::math::vec3(0.0f), 1u);
    const std::uint64_t keyExtMajor = mgfx::FrameDrawIndex::computeOpaqueSortKey(
        majorNear, mgfx::OpaqueBucket::ExtendedSingleFull, mgfx::math::vec3(0.0f), 0u);
    ok &= expect(keyCoreMajor < keyCoreMinor && keyCoreMinor < keyExtMajor,
                 "FrameDrawIndex::computeOpaqueSortKey must sort by pipeline family in upper bits, then major occluder and quantized depth band");

    return ok;
}

}  // namespace

int main() {
    const bool ok = testTierOwnership() && testFeatureSentinels() && testInstanceRecordAbi() &&
                    testAtmosphereUboSafety() && testPostProcessUniformPackerSafety() &&
                    testViewAndLightUniformPackerSafety() &&
                    testCullAndLightCullUniformPackerSafety() &&
                    testFrameDrawIndexStateSorting() && testFrameDrawIndexViewMasks() &&
                    testShadowBloomAndVolumetricFogUniformPackerSafety() &&
                    testTAAAutoExposureAndOptionalPassDivisorSafety() &&
                    testSlices30To35PackersAndCullingSafety() &&
                    testShaderSafetyGates();
    if (!ok) return 1;
    std::cout << "test_render_visual_safety passed\n";
    return 0;
}
