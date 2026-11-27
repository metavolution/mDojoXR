#pragma once

// Cold shader selection shared by native construction and observation policy.
// Optional effects have distinct artifacts: enabling a build option never
// changes the meaning of the canonical lean/default post module.
#include <array>
#include <cstddef>
#include <string_view>

#include "mgfx/PostEffectCatalog.h"
#include "mgfx/PostProcessTimeObservation.h"

namespace mgfx {

inline constexpr std::uint32_t kPostProcessShaderRecipeVersion = 1;

// Capability predicate for shaders/mobile/post_quest.frag.spv.
// Admitted when no desktop-only post-process stage or non-core/non-FXAA effect is enabled.
[[nodiscard]] constexpr bool postProcessSupportsLeanShader(
        const RenderQuality& quality) noexcept {
    if (quality.composedImageFXAA ||
        quality.vignetteEnabled ||
        quality.ambientOcclusionEnabled ||
        quality.screenSpaceReflectionsEnabled ||
        quality.volumetricLightingEnabled ||
        quality.volumetricCloudsEnabled ||
        quality.clusteredVolumetricFogEnabled ||
        selectedOptionalPostModuleCount(quality) != 0) {
        return false;
    }
    for (const auto& effect : kPostEffectCatalog) {
        if (effect.specializationId != 1U && isPostEffectEnabled(quality, effect)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] constexpr bool postProcessUsesLeanShader(
        const RenderQuality& quality, bool androidBuild) noexcept {
    return androidBuild && postProcessSupportsLeanShader(quality);
}

// The lean shader has no precipitation path. The observation describes the
// packed view, so unknown or animated weather must fail closed for this recipe.
[[nodiscard]] constexpr bool postProcessWeatherAdmitted(
        bool usesLeanShader, PostProcessTimeObservation weather) noexcept {
    return !usesLeanShader || (weather.known && !weather.animated);
}

// Quality admission is validated before construction. The optional modules
// retain the same settings layout and specialization IDs as the default shader.
[[nodiscard]] constexpr std::string_view postProcessFragmentShader(
        const RenderQuality& quality, PostStage stage, bool androidBuild) noexcept {
    if (stage == PostStage::Resolve)
        return "shaders/post_fxaa_resolve.frag.spv";
    if (quality.duotoneEnabled) {
        if (quality.duotoneImplementation == DuotoneImplementation::LinearLuminance)
            return "shaders/post.frag.MGFX_ENABLE_DUOTONE_POST_1.MGFX_POST_DUOTONE_LINEAR_1.spv";
        return "shaders/post.frag.MGFX_ENABLE_DUOTONE_POST_1.spv";
    }
    if (quality.bleachBypassEnabled) {
        if (quality.bleachBypassImplementation == BleachBypassImplementation::LumaChromaContrast)
            return "shaders/post.frag.MGFX_ENABLE_BLEACH_BYPASS_POST_1.MGFX_POST_BLEACH_LUMA_CHROMA_1.spv";
        return "shaders/post.frag.MGFX_ENABLE_BLEACH_BYPASS_POST_1.spv";
    }
    if (quality.colorBlindnessEnabled) {
        if (quality.colorVisionImplementation == ColorVisionImplementation::DisplayRgbMatrix)
            return "shaders/post.frag.MGFX_ENABLE_COLOR_VISION_POST_1.MGFX_POST_COLORVISION_DISPLAY_1.spv";
        return "shaders/post.frag.MGFX_ENABLE_COLOR_VISION_POST_1.spv";
    }
    if (quality.colorInvertEnabled) {
        if (quality.colorInvertImplementation == ColorInvertImplementation::DisplayRgb)
            return "shaders/post.frag.MGFX_ENABLE_COLOR_INVERT_POST_1.MGFX_POST_COLORINVERT_DISPLAY_1.spv";
        return "shaders/post.frag.MGFX_ENABLE_COLOR_INVERT_POST_1.spv";
    }
    return postProcessUsesLeanShader(quality, androidBuild)
        ? "shaders/mobile/post_quest.frag.spv" : "shaders/post.frag.spv";
}

struct PostProcessShaderRecipe {
    PostStage stage{};
    std::string_view vertexShaderPath;
    std::string_view fragmentShaderPath;
};

// These logical paths are the paths passed to native pipeline construction.
[[nodiscard]] constexpr PostProcessShaderRecipe postProcessShaderRecipe(
        const RenderQuality& quality, PostStage stage, bool androidBuild) noexcept {
    return {stage, "shaders/post.vert.spv",
            postProcessFragmentShader(quality, stage, androidBuild)};
}

struct PostProcessShaderRecipes {
    std::array<PostProcessShaderRecipe, 3> stages{};
    std::size_t count = 0;

    [[nodiscard]] constexpr const PostProcessShaderRecipe* begin() const noexcept {
        return stages.data();
    }
    [[nodiscard]] constexpr const PostProcessShaderRecipe* end() const noexcept {
        return stages.data() + count;
    }
};

// Direct is prepared even when composed FXAA is enabled, because individual
// views can still use the direct path. Composition and resolve are extra slots.
[[nodiscard]] constexpr PostProcessShaderRecipes postProcessShaderRecipes(
        const RenderQuality& quality, bool androidBuild) noexcept {
    PostProcessShaderRecipes result{};
    result.stages[result.count++] = postProcessShaderRecipe(quality, PostStage::Direct, androidBuild);
    if (quality.composedImageFXAA) {
        result.stages[result.count++] = postProcessShaderRecipe(quality, PostStage::Compose, androidBuild);
        result.stages[result.count++] = postProcessShaderRecipe(quality, PostStage::Resolve, androidBuild);
    }
    return result;
}

} // namespace mgfx
