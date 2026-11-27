#include "mgfx/RenderQuality.h"
#include "mgfx/PostEffectCatalog.h"
#include "mgfx/PostProcessShaderRecipe.h"
#include "mgfx/PostProcessTimeObservation.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/RenderOwnershipDrift.h"
#include "mgfx/CompositeMsaaPolicy.h"
#include "mgfx/pbr/PostProcessUniformPacker.h"
#include "../src/PostDepthDemand.h"

#include <array>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition) {
    if (!condition) throw std::runtime_error("quality production policy check failed");
}
}

int main() {
    using namespace mgfx;
    for (auto tier : std::array{QualityTier::Basic, QualityTier::Mobile,
                                QualityTier::Standard, QualityTier::High,
                                QualityTier::Ultra, QualityTier::Custom}) {
        const auto quality = RenderQuality::fromTier(tier);
        require(!quality.antialiasingFXAA && !quality.antialiasingTAA &&
                !quality.composedImageFXAA && !quality.motionBlurEnabled && !quality.lensFlaresEnabled);
        require(quality.directForwardSamples == 4 && quality.compositeSamples == 1);
        require(quality.compositeRenderMode == CompositeRenderMode::Uniform);
        require(!quality.screenSpaceReflectionsEnabled && !quality.contactShadowsEnabled);
        require(!quality.duotoneEnabled && !quality.bleachBypassEnabled);
        require(quality.bleachBypassImplementation == BleachBypassImplementation::ExperimentalOverlay);
        require(!quality.colorBlindnessEnabled &&
                quality.colorVisionImplementation == ColorVisionImplementation::LinearRgbMatrix);
        require(!quality.colorInvertEnabled &&
                quality.colorInvertImplementation == ColorInvertImplementation::LinearRgb);
        for (const auto& effect : kPostEffectCatalog)
            require(!isPostEffectEnabled(quality, effect));
        quality.validateProductionPolicy();
    }
    RenderQuality quality{};
    quality.antialiasingFXAA = true;
    quality.antialiasingTAA = true;
    quality.validateProductionPolicy();
    quality.screenSpaceReflectionsEnabled = true;
    quality.validateProductionPolicy(); // SSR remains an explicit retained feature.
    quality.screenSpaceReflectionsEnabled = false;
    for (bool RenderQuality::* field : {&RenderQuality::motionBlurEnabled,
                                         &RenderQuality::lensFlaresEnabled}) {
        quality.*field = true;
        bool rejected = false;
        try { quality.validateProductionPolicy(); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected);
        quality.*field = false;
    }
    const char* prohibited[] = {"test", "--lens-flares", "--motion-blur", "--mblur"};
    require(!quality.parseFromArgv(4, prohibited));
    require(!quality.lensFlaresEnabled && !quality.motionBlurEnabled);
    const char* enabledAA[] = {"test", "--fxaa", "--taa"};
    quality.antialiasingFXAA = quality.antialiasingTAA = false;
    require(quality.parseFromArgv(3, enabledAA));
    require(quality.antialiasingFXAA && quality.antialiasingTAA);
    quality.validateProductionPolicy();
    const char* disabled[] = {"test", "--no-lens-flares", "--no-motion-blur"};
    require(quality.parseFromArgv(3, disabled));

    // Exercise every canonical name, alias and direct-field request against
    // the same catalog policy used by production construction.
    for (const auto& effect : kPostEffectCatalog) {
        require(effect.availableInCore == (effect.specializationId == 1U ||
                effect.specializationId == 13U || effect.specializationId == 64U));
        const bool available = isPostEffectAvailable(effect);
        RenderQuality direct{};
        setPostEffectEnabled(direct, effect, true);
        bool rejected = false;
        try { direct.validateProductionPolicy(); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected == !available);
        for (const auto name : {effect.name, effect.aliases[0], effect.aliases[1]}) {
            if (name.empty()) continue;
            RenderQuality parsed{};
            const std::string flag = "--" + std::string(name);
            const char* args[] = {"test", flag.c_str()};
            require(parsed.parseFromArgv(2, args) == available);
            require(isPostEffectEnabled(parsed, effect) == available);
            parsed.validateProductionPolicy();
            const std::string offFlag = "--no-" + std::string(name);
            const char* offArgs[] = {"test", offFlag.c_str()};
            require(parsed.parseFromArgv(2, offArgs));
            require(!isPostEffectEnabled(parsed, effect));
        }
    }

    const auto* duotone = findPostEffect("duotone");
    require(duotone && !duotone->availableInCore &&
            isPostEffectAvailable(*duotone) == (MGFX_ENABLE_DUOTONE_POST != 0));
    RenderQuality duotoneOnly{};
    require(!duotoneOnly.duotoneEnabled &&
            duotoneOnly.duotoneImplementation == DuotoneImplementation::ExperimentalSmoothstep);
    duotoneOnly.duotoneEnabled = true;
    require(!selectedPostEffectsNeedPresentationTime(duotoneOnly));
    auto recipeQuality = RenderQuality::basic();
    require(postProcessUsesLeanShader(recipeQuality, true));
    require(postProcessFragmentShader(recipeQuality, PostStage::Direct, false) ==
            "shaders/post.frag.spv");
    recipeQuality.duotoneEnabled = true;
    const auto ownedDuotone = resolvePostProcessOwnership(recipeQuality);
    require(!postProcessUsesLeanShader(recipeQuality, true));
    require(postProcessFragmentShader(recipeQuality, PostStage::Direct, true) ==
            "shaders/post.frag.MGFX_ENABLE_DUOTONE_POST_1.spv");
    recipeQuality.duotoneImplementation = DuotoneImplementation::LinearLuminance;
    require(postProcessFragmentShader(recipeQuality, PostStage::Compose, false) ==
            "shaders/post.frag.MGFX_ENABLE_DUOTONE_POST_1.MGFX_POST_DUOTONE_LINEAR_1.spv");
    require(postProcessFragmentShader(recipeQuality, PostStage::Resolve, true) ==
            "shaders/post_fxaa_resolve.frag.spv");
    RenderOwnershipSnapshot duotoneSnapshot{};
    duotoneSnapshot.postProcess = ownedDuotone;
    require(resolveRenderOwnershipDrift(recipeQuality, duotoneSnapshot).duotoneRecipe);
    recipeQuality.duotoneImplementation = DuotoneImplementation::ExperimentalSmoothstep;
    require(!resolveRenderOwnershipDrift(recipeQuality, duotoneSnapshot).duotoneRecipe);
    recipeQuality.duotoneEnabled = false;
    require(resolveRenderOwnershipDrift(recipeQuality, duotoneSnapshot).duotoneRecipe);
    for (auto implementation : {DuotoneImplementation::ExperimentalSmoothstep,
                                DuotoneImplementation::LinearLuminance}) {
        duotoneOnly.duotoneImplementation = implementation;
        duotoneOnly.duotoneEnabled = false;
        duotoneOnly.validateProductionPolicy();
        duotoneOnly.duotoneEnabled = true;
        bool rejected = false;
        try { duotoneOnly.validateProductionPolicy(); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected == (MGFX_ENABLE_DUOTONE_POST == 0));
    }
    // An invalid implementation is refused even when the effect is disabled.
    duotoneOnly.duotoneEnabled = false;
    duotoneOnly.duotoneImplementation = static_cast<DuotoneImplementation>(255);
    bool invalidDuotoneRejected = false;
    try { duotoneOnly.validateProductionPolicy(); }
    catch (const std::invalid_argument&) { invalidDuotoneRejected = true; }
    require(invalidDuotoneRejected);

    const auto* bleach = findPostEffect("bleach-bypass");
    require(bleach && bleach == findPostEffect("bleachbypass") &&
            bleach->specializationId == 52U && !bleach->availableInCore &&
            isPostEffectAvailable(*bleach) == (MGFX_ENABLE_BLEACH_BYPASS_POST != 0));
    auto bleachOnly = RenderQuality::basic();
    require(!bleachOnly.bleachBypassEnabled &&
            bleachOnly.bleachBypassImplementation == BleachBypassImplementation::ExperimentalOverlay);
    require(bleachOnly.summary().find("bleachBypassImplementation=experimental-overlay") != std::string::npos);
    bleachOnly.bleachBypassEnabled = true;
    require(!selectedPostEffectsNeedPresentationTime(bleachOnly));
    require(makePostSpecializationValues(bleachOnly, false)[52] == 1U);
    require(!resolvePresentationAttachmentPlan(bleachOnly).normalGBuffer);
    require(resolveDirectForwardFeatureBlocker(bleachOnly) == DirectForwardBlocker::PostEffect);
    for (auto implementation : {BleachBypassImplementation::ExperimentalOverlay,
                                BleachBypassImplementation::LumaChromaContrast}) {
        bleachOnly.bleachBypassImplementation = implementation;
        bleachOnly.bleachBypassEnabled = false;
        bleachOnly.validateProductionPolicy();
        bleachOnly.bleachBypassEnabled = true;
        bool bleachRejected = false;
        try { bleachOnly.validateProductionPolicy(); }
        catch (const std::invalid_argument&) { bleachRejected = true; }
        require(bleachRejected == (MGFX_ENABLE_BLEACH_BYPASS_POST == 0));
        const auto expected = implementation == BleachBypassImplementation::ExperimentalOverlay
            ? "shaders/post.frag.MGFX_ENABLE_BLEACH_BYPASS_POST_1.spv"
            : "shaders/post.frag.MGFX_ENABLE_BLEACH_BYPASS_POST_1.MGFX_POST_BLEACH_LUMA_CHROMA_1.spv";
        for (bool android : {false, true}) {
            require(!postProcessUsesLeanShader(bleachOnly, android));
            for (auto stage : {PostStage::Direct, PostStage::Compose})
                require(postProcessFragmentShader(bleachOnly, stage, android) == expected);
            require(postProcessFragmentShader(bleachOnly, PostStage::Resolve, android) ==
                    "shaders/post_fxaa_resolve.frag.spv");
        }
    }
    require(bleachOnly.summary().find("bleachBypassImplementation=luma-chroma-contrast") != std::string::npos);
    RenderOwnershipSnapshot bleachSnapshot{};
    bleachSnapshot.postProcess = resolvePostProcessOwnership(bleachOnly);
    require(!resolveRenderOwnershipDrift(bleachOnly, bleachSnapshot).bleachBypassRecipe);
    auto otherBleach = bleachOnly;
    otherBleach.bleachBypassImplementation = BleachBypassImplementation::ExperimentalOverlay;
    require(resolveRenderOwnershipDrift(otherBleach, bleachSnapshot).bleachBypassRecipe);
    bleachSnapshot.postProcess = resolvePostProcessOwnership(otherBleach);
    require(resolveRenderOwnershipDrift(bleachOnly, bleachSnapshot).bleachBypassRecipe);
    auto withoutBleach = bleachOnly;
    withoutBleach.bleachBypassEnabled = false;
    require(resolvePostProcessOwnership(withoutBleach).bleachBypassImplementation ==
            BleachBypassImplementation::ExperimentalOverlay);
    const auto bleachDrift = resolveRenderOwnershipDrift(withoutBleach, bleachSnapshot);
    require(bleachDrift.bleachBypassRecipe && bleachDrift.any());
    bleachSnapshot.postProcess = resolvePostProcessOwnership(withoutBleach);
    require(resolveRenderOwnershipDrift(bleachOnly, bleachSnapshot).bleachBypassRecipe);
    otherBleach.bleachBypassEnabled = false;
    require(!resolveRenderOwnershipDrift(otherBleach, bleachSnapshot).bleachBypassRecipe);
    bleachSnapshot.postProcess = resolvePostProcessOwnership(otherBleach);
    require(!resolveRenderOwnershipDrift(withoutBleach, bleachSnapshot).bleachBypassRecipe);
    withoutBleach.bleachBypassImplementation = static_cast<BleachBypassImplementation>(255);
    require(withoutBleach.summary().find("bleachBypassImplementation=invalid") != std::string::npos);
    bool invalidBleachRejected = false;
    try { withoutBleach.validateProductionPolicy(); }
    catch (const std::invalid_argument&) { invalidBleachRejected = true; }
    require(invalidBleachRejected);
    withoutBleach.bleachBypassEnabled = true;
    invalidBleachRejected = false;
    try { withoutBleach.validateProductionPolicy(); }
    catch (const std::invalid_argument& error) {
        invalidBleachRejected = std::string(error.what()).find("invalid bleach bypass implementation") != std::string::npos;
    }
    require(invalidBleachRejected);
    bleachOnly.duotoneEnabled = true;
    bool combinedRejected = false;
    try { bleachOnly.validateProductionPolicy(); }
    catch (const std::invalid_argument& error) {
        combinedRejected = std::string(error.what()).find("cannot be combined") != std::string::npos;
    }
    require(combinedRejected);

    const auto staticWeather = observePostProcessWeatherTime(0.0f, 0.0f, 0.0f);
    const auto* vision = findPostEffect("color-blindness");
    require(vision && vision == findPostEffect("colorblind") && vision->specializationId == 29U &&
            !vision->availableInCore && !vision->mayReadPresentationTime &&
            isPostEffectAvailable(*vision) == (MGFX_ENABLE_COLOR_VISION_POST != 0));
    auto visionQuality = RenderQuality::basic();
    require(visionQuality.summary().find("colorVisionImplementation=linear-rgb-matrix") != std::string::npos);
    PostProcessConfig visionConfig{};
    visionConfig.colorBlindnessType = 2;
    visionConfig.colorBlindnessStrength = 0.4f;
    const auto disabledVision = pbr::packPostProcessSettingsBlock(visionQuality, visionConfig, 1.0f);
    require(disabledVision.colorBlindnessType == 0 && disabledVision.colorBlindnessStrength == 0.0f &&
            makePostSpecializationValues(visionQuality, false)[29] == 0U);
    for (auto implementation : {ColorVisionImplementation::LinearRgbMatrix,
                                ColorVisionImplementation::DisplayRgbMatrix}) {
        visionQuality.colorVisionImplementation = implementation;
        visionQuality.colorBlindnessEnabled = false;
        visionQuality.validateProductionPolicy();
        require(resolvePostProcessOwnership(visionQuality).colorVisionImplementation ==
                ColorVisionImplementation::LinearRgbMatrix);
        require(postProcessFragmentShader(visionQuality, PostStage::Direct, false) == "shaders/post.frag.spv" &&
                postProcessFragmentShader(visionQuality, PostStage::Direct, true) == "shaders/mobile/post_quest.frag.spv");
        visionQuality.colorBlindnessEnabled = true;
        bool unavailable = false;
        try { visionQuality.validateProductionPolicy(); }
        catch (const std::invalid_argument&) { unavailable = true; }
        require(unavailable == (MGFX_ENABLE_COLOR_VISION_POST == 0));
        require(!selectedPostEffectsNeedPresentationTime(visionQuality) &&
                !requiresPostProcessTime(selectedPostEffectsNeedPresentationTime(visionQuality), staticWeather) &&
                makePostSpecializationValues(visionQuality, false)[29] == 1U &&
                resolveDirectForwardFeatureBlocker(visionQuality) == DirectForwardBlocker::PostEffect);
        for (int type : {1, 2, 3}) {
            visionConfig.colorBlindnessType = type;
            const auto packed = pbr::packPostProcessSettingsBlock(visionQuality, visionConfig, 1.0f);
            require(packed.colorBlindnessType == type && packed.colorBlindnessStrength == 0.4f);
            require((pbr::computePostProcessActiveGroupMask(packed) & pbr::kPostGroupDisplayStylization) != 0);
        }
        visionConfig.colorBlindnessType = 0;
        const auto identityType = pbr::packPostProcessSettingsBlock(visionQuality, visionConfig, 1.0f);
        require(identityType.colorBlindnessType == 0 && identityType.colorBlindnessStrength == 0.0f);
        require((pbr::computePostProcessActiveGroupMask(identityType) & pbr::kPostGroupDisplayStylization) == 0);
        for (int invalidType : {-1, 4, 255}) {
            visionConfig.colorBlindnessType = invalidType;
            const auto invalidPacked = pbr::packPostProcessSettingsBlock(visionQuality, visionConfig, 1.0f);
            require(invalidPacked.colorBlindnessType == 0 && invalidPacked.colorBlindnessStrength == 0.0f);
            require((pbr::computePostProcessActiveGroupMask(invalidPacked) & pbr::kPostGroupDisplayStylization) == 0);
        }
        visionConfig.colorBlindnessType = 1;
        visionConfig.colorBlindnessStrength = 0.0f;
        const auto identityStrength = pbr::packPostProcessSettingsBlock(visionQuality, visionConfig, 1.0f);
        require(identityStrength.colorBlindnessStrength == 0.0f);
        require((pbr::computePostProcessActiveGroupMask(identityStrength) & pbr::kPostGroupDisplayStylization) == 0);
        visionConfig.colorBlindnessStrength = 0.4f;
        const auto expected = implementation == ColorVisionImplementation::LinearRgbMatrix
            ? "shaders/post.frag.MGFX_ENABLE_COLOR_VISION_POST_1.spv"
            : "shaders/post.frag.MGFX_ENABLE_COLOR_VISION_POST_1.MGFX_POST_COLORVISION_DISPLAY_1.spv";
        for (bool android : {false, true}) {
            require(!postProcessUsesLeanShader(visionQuality, android));
            for (auto stage : {PostStage::Direct, PostStage::Compose})
                require(postProcessFragmentShader(visionQuality, stage, android) == expected);
            require(postProcessFragmentShader(visionQuality, PostStage::Resolve, android) ==
                    "shaders/post_fxaa_resolve.frag.spv");
            auto composedVision = visionQuality;
            composedVision.composedImageFXAA = true;
            const auto recipes = postProcessShaderRecipes(composedVision, android);
            require(recipes.count == 3 && recipes.stages[0].fragmentShaderPath == expected &&
                    recipes.stages[1].fragmentShaderPath == expected &&
                    recipes.stages[2].fragmentShaderPath == "shaders/post_fxaa_resolve.frag.spv");
        }
        for (bool RenderQuality::* other : {&RenderQuality::duotoneEnabled,
                                             &RenderQuality::bleachBypassEnabled}) {
            auto incompatible = visionQuality;
            incompatible.*other = true;
            bool rejected = false;
            try { incompatible.validateProductionPolicy(); }
            catch (const std::invalid_argument& error) {
                rejected = std::string(error.what()).find("cannot be combined") != std::string::npos;
            }
            require(rejected);
        }
    }
    require(visionQuality.summary().find("colorVisionImplementation=display-rgb-matrix") != std::string::npos);
    RenderOwnershipSnapshot visionSnapshot{};
    visionSnapshot.postProcess = resolvePostProcessOwnership(visionQuality);
    require(visionSnapshot.postProcess.colorVision &&
            !resolveRenderOwnershipDrift(visionQuality, visionSnapshot).colorVisionRecipe);
    auto linearVision = visionQuality;
    linearVision.colorVisionImplementation = ColorVisionImplementation::LinearRgbMatrix;
    auto visionDrift = resolveRenderOwnershipDrift(linearVision, visionSnapshot);
    require(visionDrift.colorVisionRecipe && visionDrift.any());
    visionSnapshot.postProcess = resolvePostProcessOwnership(linearVision);
    require(resolveRenderOwnershipDrift(visionQuality, visionSnapshot).colorVisionRecipe);
    auto withoutVision = visionQuality;
    withoutVision.colorBlindnessEnabled = false;
    require(resolveRenderOwnershipDrift(withoutVision, visionSnapshot).colorVisionRecipe);
    visionSnapshot.postProcess = resolvePostProcessOwnership(withoutVision);
    require(resolveRenderOwnershipDrift(visionQuality, visionSnapshot).colorVisionRecipe);
    auto withoutLinearVision = withoutVision;
    withoutLinearVision.colorVisionImplementation = ColorVisionImplementation::LinearRgbMatrix;
    require(!resolveRenderOwnershipDrift(withoutLinearVision, visionSnapshot).colorVisionRecipe &&
            !resolveRenderOwnershipDrift(withoutVision, visionSnapshot).colorVisionRecipe);
    auto invalidVision = withoutVision;
    invalidVision.colorVisionImplementation = static_cast<ColorVisionImplementation>(255);
    require(invalidVision.summary().find("colorVisionImplementation=invalid") != std::string::npos);
    bool invalidVisionRejected = false;
    try { invalidVision.validateProductionPolicy(); }
    catch (const std::invalid_argument& error) {
        invalidVisionRejected = std::string(error.what()).find("invalid color vision implementation") != std::string::npos;
    }
    require(invalidVisionRejected);

    const auto* negative = findPostEffect("color-invert");
    require(negative && negative == findPostEffect("negative") && negative->specializationId == 47U &&
            !negative->availableInCore && !negative->mayReadPresentationTime &&
            isPostEffectAvailable(*negative) == (MGFX_ENABLE_COLOR_INVERT_POST != 0));
    for (const char* flag : {"--negative", "--color-invert"}) {
        auto parsed = RenderQuality::basic();
        const char* args[] = {"test", flag};
        require(parsed.parseFromArgv(2, args) == (MGFX_ENABLE_COLOR_INVERT_POST != 0));
        require(parsed.colorInvertEnabled == (MGFX_ENABLE_COLOR_INVERT_POST != 0));
    }
    auto invert = RenderQuality::basic();
    PostProcessConfig invertConfig{};
    invertConfig.colorInvertStrength = 0.4f;
    for (auto implementation : {ColorInvertImplementation::LinearRgb, ColorInvertImplementation::DisplayRgb}) {
        invert.colorInvertImplementation = implementation;
        invert.colorInvertEnabled = false;
        invert.validateProductionPolicy();
        const auto inactive = resolvePostProcessOwnership(invert);
        require(!inactive.colorInvert && inactive.colorInvertImplementation == ColorInvertImplementation::LinearRgb);
        require(pbr::packPostProcessSettingsBlock(invert, invertConfig, 1.0f).colorInvertStrength == 0.0f);
        require(postProcessFragmentShader(invert, PostStage::Direct, false) == "shaders/post.frag.spv" &&
                postProcessFragmentShader(invert, PostStage::Direct, true) == "shaders/mobile/post_quest.frag.spv");
        invert.colorInvertEnabled = true;
        bool unavailable = false;
        try { invert.validateProductionPolicy(); }
        catch (const std::invalid_argument&) { unavailable = true; }
        require(unavailable == (MGFX_ENABLE_COLOR_INVERT_POST == 0));
        const auto values = makePostSpecializationValues(invert, false);
        unsigned enabled = 0;
        for (std::size_t i = 0; i < kPostEffectSpecializationCount; ++i) enabled += values[i];
        require(enabled == 1U && values[47] == 1U && !selectedPostEffectsNeedPresentationTime(invert) &&
                !requiresPostProcessTime(selectedPostEffectsNeedPresentationTime(invert), staticWeather));
        const auto attachments = resolvePresentationAttachmentPlan(invert);
        require(!attachments.normalGBuffer && !attachments.velocityBuffer && !attachments.opaqueSceneCapture &&
                !postDepthDemand(false, 0.0f, 0.0f));
        require(resolveDirectForwardFeatureBlocker(invert) == DirectForwardBlocker::PostEffect);
        const auto packed = pbr::packPostProcessSettingsBlock(invert, invertConfig, 1.0f);
        require(packed.colorInvertStrength == 0.4f &&
                (pbr::computePostProcessActiveGroupMask(packed) & pbr::kPostGroupDisplayStylization));
        const auto expected = implementation == ColorInvertImplementation::LinearRgb
            ? "shaders/post.frag.MGFX_ENABLE_COLOR_INVERT_POST_1.spv"
            : "shaders/post.frag.MGFX_ENABLE_COLOR_INVERT_POST_1.MGFX_POST_COLORINVERT_DISPLAY_1.spv";
        for (bool android : {false, true}) {
            require(!postProcessUsesLeanShader(invert, android));
            for (auto stage : {PostStage::Direct, PostStage::Compose})
                require(postProcessFragmentShader(invert, stage, android) == expected);
            require(postProcessFragmentShader(invert, PostStage::Resolve, android) ==
                    "shaders/post_fxaa_resolve.frag.spv");
            auto composed = invert;
            composed.composedImageFXAA = true;
            const auto recipes = postProcessShaderRecipes(composed, android);
            require(recipes.count == 3 && recipes.stages[0].fragmentShaderPath == expected &&
                    recipes.stages[1].fragmentShaderPath == expected &&
                    recipes.stages[2].fragmentShaderPath == "shaders/post_fxaa_resolve.frag.spv");
        }
        for (bool RenderQuality::* other : {&RenderQuality::duotoneEnabled,
                                             &RenderQuality::bleachBypassEnabled,
                                             &RenderQuality::colorBlindnessEnabled}) {
            auto incompatible = invert;
            incompatible.*other = true;
            bool rejected = false;
            try { incompatible.validateProductionPolicy(); }
            catch (const std::invalid_argument& error) {
                rejected = std::string(error.what()).find("cannot be combined") != std::string::npos;
            }
            require(rejected);
        }
    }
    require(invert.summary().find("colorInvertImplementation=display-rgb") != std::string::npos);
    RenderOwnershipSnapshot invertSnapshot{};
    invertSnapshot.postProcess = resolvePostProcessOwnership(invert);
    require(invertSnapshot.postProcess.colorInvert &&
            !resolveRenderOwnershipDrift(invert, invertSnapshot).colorInvertRecipe);
    auto linearInvert = invert;
    linearInvert.colorInvertImplementation = ColorInvertImplementation::LinearRgb;
    auto invertDrift = resolveRenderOwnershipDrift(linearInvert, invertSnapshot);
    require(invertDrift.colorInvertRecipe && invertDrift.any());
    invertSnapshot.postProcess = resolvePostProcessOwnership(linearInvert);
    require(resolveRenderOwnershipDrift(invert, invertSnapshot).colorInvertRecipe);
    auto withoutInvert = invert;
    withoutInvert.colorInvertEnabled = false;
    require(resolveRenderOwnershipDrift(withoutInvert, invertSnapshot).colorInvertRecipe);
    invertSnapshot.postProcess = resolvePostProcessOwnership(withoutInvert);
    require(resolveRenderOwnershipDrift(invert, invertSnapshot).colorInvertRecipe);
    auto withoutLinearInvert = withoutInvert;
    withoutLinearInvert.colorInvertImplementation = ColorInvertImplementation::LinearRgb;
    require(!resolveRenderOwnershipDrift(withoutLinearInvert, invertSnapshot).colorInvertRecipe &&
            !resolveRenderOwnershipDrift(withoutInvert, invertSnapshot).colorInvertRecipe);
    auto invalidInvert = withoutInvert;
    invalidInvert.colorInvertImplementation = static_cast<ColorInvertImplementation>(255);
    require(invalidInvert.summary().find("colorInvertImplementation=invalid") != std::string::npos);
    for (bool enabled : {false, true}) {
        invalidInvert.colorInvertEnabled = enabled;
        bool rejected = false;
        try { invalidInvert.validateProductionPolicy(); }
        catch (const std::invalid_argument& error) {
            rejected = std::string(error.what()).find("invalid color invert implementation") != std::string::npos;
        }
        require(rejected);
    }

    RenderQuality composite = RenderQuality::basic();
    const char* four[] = {"test", "--composite-msaa=4"};
    require(composite.parseFromArgv(2, four));
    require(composite.compositeSamples == 4 && composite.tier == QualityTier::Custom);
    require(composite.summary().find("compositeMsaa=4") != std::string::npos);
    for (const char* arg : {"--composite-msaa=4junk", "--composite-msaa=2",
                            "--composite-msaa=", "--composite-msaa=4294967296",
                            "--composite-msaa=-1"}) {
        const char* invalid[] = {"test", arg};
        require(!composite.parseFromArgv(2, invalid));
        require(composite.compositeSamples == 4);
    }
    const char* one[] = {"test", "--composite-msaa=1"};
    require(composite.parseFromArgv(2, one) && composite.compositeSamples == 1);
    composite.compositeSamples = 2;
    bool rejected = false;
    try { composite.validateProductionPolicy(); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected);

    CompositeRenderMode parsedMode=CompositeRenderMode::Uniform;
    require(parseCompositeRenderMode("opaque-msaa",parsedMode) && parsedMode==CompositeRenderMode::OpaqueMsaa);
    require(std::string(compositeRenderModeName(parsedMode))=="opaque-msaa");
    require(!parseCompositeRenderMode("opaque",parsedMode) && !parseCompositeRenderMode(nullptr,parsedMode) &&
            parsedMode==CompositeRenderMode::OpaqueMsaa);
    RenderQuality mixed=RenderQuality::basic();
    const char* mixedArgs[]={"test","--render-mode=opaque-msaa","--composite-msaa=4"};
    require(mixed.parseFromArgv(3,mixedArgs));
    require(mixed.compositeRenderMode==CompositeRenderMode::OpaqueMsaa && mixed.compositeSamples==4 &&
            mixed.tier==QualityTier::Custom && mixed.summary().find("renderMode=opaque-msaa")!=std::string::npos);
    mixed.validateProductionPolicy();
    require(compositeMsaaSupportsQuality(mixed));
    const char* invalidMode[]={"test","--render-mode=OPAQUE-MSAA"};
    require(!mixed.parseFromArgv(2,invalidMode) && mixed.compositeRenderMode==CompositeRenderMode::OpaqueMsaa);
    const auto configPath=std::filesystem::path(__FILE__).parent_path()/"test_opaque_msaa_config.conf";
    RenderQuality fromFile=RenderQuality::basic();
    require(fromFile.loadFromFile(configPath.string().c_str()) &&
            fromFile.compositeRenderMode==CompositeRenderMode::OpaqueMsaa && fromFile.compositeSamples==4);
    fromFile.validateProductionPolicy();
    mixed.compositeSamples=1;
    require(!compositeMsaaSupportsQuality(mixed));
    rejected=false;try {mixed.validateProductionPolicy();}catch(const std::invalid_argument&){rejected=true;}
    require(rejected);
    mixed.compositeSamples=4; mixed.presentationPath=PresentationPath::DirectForward;
    require(!compositeMsaaSupportsQuality(mixed));
    rejected=false;try {mixed.validateProductionPolicy();}catch(const std::invalid_argument&){rejected=true;}
    require(rejected);
    mixed.presentationPath=PresentationPath::HdrComposite;
    mixed.compositeRenderMode=static_cast<CompositeRenderMode>(255);
    require(!compositeMsaaSupportsQuality(mixed));
    rejected=false;try {mixed.validateProductionPolicy();}catch(const std::invalid_argument&){rejected=true;}
    require(rejected);
    mixed.compositeRenderMode=CompositeRenderMode::OpaqueMsaa;

    constexpr VkFormat hdr = VK_FORMAT_R16G16B16A16_SFLOAT;
    constexpr VkFormat output = VK_FORMAT_B8G8R8A8_SRGB;
    constexpr VkFormat depth = VK_FORMAT_D32_SFLOAT;
    composite.compositeSamples = 4;
    require(compositeMsaaSupportsQuality(composite));
    composite.antialiasingFXAA = true;
    require(compositeMsaaSupportsQuality(composite));
    composite.antialiasingFXAA = false;
    composite.refractionEnabled = true;
    require(compositeMsaaSupportsQuality(composite));
    composite.refractionEnabled = false;
    for (bool RenderQuality::* field : {
             &RenderQuality::antialiasingTAA, &RenderQuality::variableRateShadingEnabled,
             &RenderQuality::ambientOcclusionEnabled,
             &RenderQuality::screenSpaceReflectionsEnabled,
             &RenderQuality::volumetricLightingEnabled,
             &RenderQuality::clusteredVolumetricFogEnabled,
             &RenderQuality::contactShadowsEnabled,
             &RenderQuality::screenSpaceGlobalIlluminationEnabled,
             &RenderQuality::scannerVisionEnabled}) {
        composite.*field = true;
        require(!compositeMsaaSupportsQuality(composite));
        // The established single-sample route retains these consumers; other
        // independent production policies may still reject a quality request.
        composite.compositeSamples = 1;
        require(compositeMsaaSupportsQuality(composite));
        composite.compositeSamples = 4;
        composite.*field = false;
    }
    composite.ambientOcclusionEnabled = true;
    composite.ambientOcclusionMode = AmbientOcclusionMode::GTAO;
    require(!compositeMsaaSupportsQuality(composite));
    composite.ambientOcclusionEnabled = false;
    composite.compositeSamples = 2;
    require(!compositeMsaaSupportsQuality(composite));
    composite.compositeSamples = 4;
    auto path = resolvePresentationPathPlan(composite);
    require(path.samples == 4 && path.requestedSamples == 4 && !path.downgraded);
    auto pipeline = resolvePresentationPipelinePlan(path, hdr, output, depth);
    require(pipeline.scene.samples == VK_SAMPLE_COUNT_4_BIT &&
            pipeline.text.samples == VK_SAMPLE_COUNT_1_BIT && pipeline.translucent==pipeline.scene && !pipeline.directOutput);
    auto mixedPath=resolvePresentationPathPlan(mixed);
    auto mixedPipeline=resolvePresentationPipelinePlan(mixedPath,hdr,output,depth);
    require(mixedPipeline.scene.samples==VK_SAMPLE_COUNT_4_BIT &&
            mixedPipeline.translucent.samples==VK_SAMPLE_COUNT_1_BIT &&
            mixedPipeline.translucent.colorFormat==mixedPipeline.scene.colorFormat &&
            mixedPipeline.translucent.depthFormat==mixedPipeline.scene.depthFormat && !mixedPipeline.directOutput);
    mixedPath.samples=1;
    rejected=false;try {(void)resolvePresentationPipelinePlan(mixedPath,hdr,output,depth);}
    catch(const std::invalid_argument&){rejected=true;}
    require(rejected);
    mixedPath.samples=4; mixedPath.compositeRenderMode=static_cast<CompositeRenderMode>(255);
    rejected=false;try {(void)resolvePresentationPipelinePlan(mixedPath,hdr,output,depth);}
    catch(const std::invalid_argument&){rejected=true;}
    require(rejected);
    path.samples = 2;
    rejected = false;
    try { (void)resolvePresentationPipelinePlan(path, hdr, output, depth); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected);

    auto direct = RenderQuality::basic();
    direct.presentationPath = PresentationPath::DirectForward;
    direct.compositeSamples = 4;
    PresentationPathSupport support{};
    support.directGraphAvailable = support.stage1Lighting = support.srgbColorAttachment = true;
    support.outputLayout = PresentationOutputLayout::SingleView;
    support.colorSampleMask = support.depthSampleMask = 1U | 2U | 4U;
    path = resolvePresentationPathPlan(direct, support);
    require(path.directForward() && path.samples == 4 && !path.sampleCountReduced);
    // Inline FXAA remains replaceable by direct MSAA; composed AA requires
    // its post graph and construction-owned resources.
    direct.antialiasingFXAA = true;
    require(resolvePresentationPathPlan(direct, support).directForward());
    direct.composedImageFXAA = true;
    const auto composedPath = resolvePresentationPathPlan(direct, support);
    require(!composedPath.directForward() && composedPath.downgraded && composedPath.fxaa &&
            composedPath.blocker == DirectForwardBlocker::PostEffect);
    RenderOwnershipSnapshot composedOwned{};
    composedOwned.postProcess = resolvePostProcessOwnership(direct);
    composedOwned.presentationSupport = support;
    composedOwned.presentationPath = composedPath;
    require(!resolveRenderOwnershipDrift(direct, composedOwned).composedImageFXAA);
    auto inlineQuality = direct;
    inlineQuality.composedImageFXAA = false;
    auto composedDrift = resolveRenderOwnershipDrift(inlineQuality, composedOwned);
    require(composedDrift.composedImageFXAA && composedDrift.any());
    composedOwned.postProcess = resolvePostProcessOwnership(inlineQuality);
    composedOwned.presentationPath = resolvePresentationPathPlan(inlineQuality, support);
    composedDrift = resolveRenderOwnershipDrift(direct, composedOwned);
    require(composedDrift.composedImageFXAA && composedDrift.any());
    direct.antialiasingFXAA = direct.composedImageFXAA = false;
    pipeline = resolvePresentationPipelinePlan(path, hdr, output, depth);
    require(pipeline.directOutput && pipeline.scene.samples == VK_SAMPLE_COUNT_4_BIT &&
            pipeline.text.samples == VK_SAMPLE_COUNT_4_BIT && pipeline.translucent==pipeline.scene);
    auto invalidDirectPath=path;
    invalidDirectPath.compositeRenderMode=CompositeRenderMode::OpaqueMsaa;
    rejected=false;try {(void)resolvePresentationPipelinePlan(invalidDirectPath,hdr,output,depth);}
    catch(const std::invalid_argument&){rejected=true;}
    require(rejected);
    support.colorSampleMask = support.depthSampleMask = 1U | 2U;
    path = resolvePresentationPathPlan(direct, support);
    require(path.directForward() && path.samples == 2 && path.sampleCountReduced);
    support.directGraphAvailable = false;
    path = resolvePresentationPathPlan(direct, support);
    require(!path.directForward() && path.downgraded && path.samples == 4 &&
            path.requestedSamples == 4 && !path.sampleCountReduced);
    pipeline = resolvePresentationPipelinePlan(path, hdr, output, depth);
    require(pipeline.scene.samples == VK_SAMPLE_COUNT_4_BIT &&
            pipeline.text.samples == VK_SAMPLE_COUNT_1_BIT);

    RenderOwnershipSnapshot owned{};
    owned.presentationSupport = support;
    owned.presentationPath = path;
    require(!resolveRenderOwnershipDrift(direct, owned).presentationPath);
    direct.compositeSamples = 1;
    require(resolveRenderOwnershipDrift(direct, owned).presentationPath);
    owned.presentationPath=resolvePresentationPathPlan(mixed,owned.presentationSupport);
    require(!resolveRenderOwnershipDrift(mixed,owned).presentationPath);
    mixed.compositeRenderMode=CompositeRenderMode::Uniform;
    require(resolveRenderOwnershipDrift(mixed,owned).presentationPath);
}
