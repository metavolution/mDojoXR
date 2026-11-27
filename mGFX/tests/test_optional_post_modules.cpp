#include "mgfx/PostEffectCatalog.h"
#include "mgfx/PostProcessShaderRecipe.h"

#include <array>
#include <bit>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <type_traits>

using namespace mgfx;

namespace {
constexpr std::array<unsigned, 4> ids{29, 47, 48, 52};
constexpr std::array<bool RenderQuality::*, 4> flags{
    &RenderQuality::colorBlindnessEnabled,
    &RenderQuality::colorInvertEnabled, &RenderQuality::duotoneEnabled,
    &RenderQuality::bleachBypassEnabled};
constexpr std::array<bool, 4> built{
    MGFX_ENABLE_COLOR_VISION_POST != 0,
    MGFX_ENABLE_COLOR_INVERT_POST != 0, MGFX_ENABLE_DUOTONE_POST != 0,
    MGFX_ENABLE_BLEACH_BYPASS_POST != 0};
static_assert(std::is_trivially_copyable_v<OptionalPostModule>);
static_assert(noexcept(selectedOptionalPostModuleCount(RenderQuality{})));
static_assert(selectedOptionalPostModuleCount(RenderQuality{}) == 0);

void check(bool value, std::string_view name) {
    if (!value) { std::cerr << "FAIL " << name << '\n'; std::exit(1); }
}

bool oldAvailability(unsigned id) {
    return id == 1 || id == 13 || id == 64 ||
        (id == 29 && built[0]) || (id == 47 && built[1]) ||
        (id == 48 && built[2]) || (id == 52 && built[3]);
}

RenderQuality requested(unsigned mask) {
    RenderQuality q{};
    for (unsigned i = 0; i != flags.size(); ++i) q.*flags[i] = (mask & (1U << i)) != 0;
    return q;
}

void recipes() {
    constexpr std::array<std::string_view, 4> pathsA{
        "shaders/post.frag.MGFX_ENABLE_COLOR_VISION_POST_1.spv",
        "shaders/post.frag.MGFX_ENABLE_COLOR_INVERT_POST_1.spv",
        "shaders/post.frag.MGFX_ENABLE_DUOTONE_POST_1.spv",
        "shaders/post.frag.MGFX_ENABLE_BLEACH_BYPASS_POST_1.spv"};
    constexpr std::array<std::string_view, 4> pathsB{
        "shaders/post.frag.MGFX_ENABLE_COLOR_VISION_POST_1.MGFX_POST_COLORVISION_DISPLAY_1.spv",
        "shaders/post.frag.MGFX_ENABLE_COLOR_INVERT_POST_1.MGFX_POST_COLORINVERT_DISPLAY_1.spv",
        "shaders/post.frag.MGFX_ENABLE_DUOTONE_POST_1.MGFX_POST_DUOTONE_LINEAR_1.spv",
        "shaders/post.frag.MGFX_ENABLE_BLEACH_BYPASS_POST_1.MGFX_POST_BLEACH_LUMA_CHROMA_1.spv"};
    for (auto tier : {QualityTier::Basic, QualityTier::Mobile, QualityTier::Standard,
                      QualityTier::High, QualityTier::Ultra, QualityTier::Custom})
      for (bool android : {false, true}) for (bool composed : {false, true}) {
        auto q = requested(0); q.tier = tier; q.composedImageFXAA = composed;
        const bool lean = android && !composed;
        check(postProcessUsesLeanShader(q, android) == lean, "android_lean_empty");
        check(postProcessFragmentShader(q, PostStage::Direct, android) ==
            (lean ? "shaders/mobile/post_quest.frag.spv" : "shaders/post.frag.spv"), "default_recipe");
        for (unsigned i = 0; i < flags.size(); ++i) for (unsigned variant = 0; variant < 2; ++variant) {
            auto selected = q; selected.*flags[i] = true;
            selected.colorVisionImplementation = static_cast<ColorVisionImplementation>(variant);
            selected.colorInvertImplementation = static_cast<ColorInvertImplementation>(variant);
            selected.duotoneImplementation = static_cast<DuotoneImplementation>(variant);
            selected.bleachBypassImplementation = static_cast<BleachBypassImplementation>(variant);
            check(!postProcessUsesLeanShader(selected, android), "android_lean_selected");
            const auto recipe = postProcessShaderRecipes(selected, android);
            check(recipe.count == (composed ? 3U : 1U), "recipe_count");
            for (std::size_t j = 0; j < recipe.count; ++j) {
                const auto expected = j == 2 ? "shaders/post_fxaa_resolve.frag.spv" :
                    (variant ? pathsB[i] : pathsA[i]);
                check(recipe.stages[j].fragmentShaderPath == expected &&
                      recipe.stages[j].vertexShaderPath == "shaders/post.vert.spv", "canonical_recipe_path");
            }
        }
    }

    // Independent checks of the explicit capability gates and effect catalog.
    auto q = requested(0);
    for (auto flag : {&RenderQuality::vignetteEnabled, &RenderQuality::ambientOcclusionEnabled,
                      &RenderQuality::screenSpaceReflectionsEnabled, &RenderQuality::volumetricLightingEnabled,
                      &RenderQuality::volumetricCloudsEnabled, &RenderQuality::clusteredVolumetricFogEnabled}) {
        auto blocked = q; blocked.*flag = true;
        check(!postProcessUsesLeanShader(blocked, true), "android_lean_capability_blocked");
    }
    for (const auto& effect : kPostEffectCatalog) {
        auto selected = q; selected.*effect.enabledFlag = true;
        check(postProcessUsesLeanShader(selected, true) == (effect.specializationId == 1U),
              "android_lean_effect_capability");
    }
    const auto dry = observePostProcessWeatherTime(0.0f, 0.0f, 0.0f);
    const auto rain = observePostProcessWeatherTime(0.5f, 0.0f, 0.0f);
    const auto snow = observePostProcessWeatherTime(0.0f, 0.5f, 0.0f);
    const bool leanAndroid = postProcessUsesLeanShader(q, true);
    const bool desktop = postProcessUsesLeanShader(q, false);
    check(postProcessWeatherAdmitted(leanAndroid, dry), "lean_dry_admitted");
    check(!postProcessWeatherAdmitted(leanAndroid, rain), "lean_rain_refused");
    check(!postProcessWeatherAdmitted(leanAndroid, snow), "lean_snow_refused");
    check(!postProcessWeatherAdmitted(leanAndroid, observePostProcessWeatherTime(0.0f, 0.0f, 0.5f)),
          "lean_animated_weather_refused");
    check(!postProcessWeatherAdmitted(leanAndroid, {}), "lean_unknown_refused");
    check(postProcessWeatherAdmitted(desktop, rain) && postProcessWeatherAdmitted(desktop, {}),
          "desktop_weather_unrestricted");
    q.volumetricLightingEnabled = true;
    const bool fullAndroid = postProcessUsesLeanShader(q, true);
    check(postProcessWeatherAdmitted(fullAndroid, rain) && postProcessWeatherAdmitted(fullAndroid, {}),
          "android_full_weather_unrestricted");
}

#ifdef TEST_REAL_POLICY
void policy() {
    for (unsigned mask = 0; mask < 16; ++mask) {
        for (unsigned descriptor = 0; descriptor < kPostEffectCatalog.size(); ++descriptor) {
            auto q = requested(mask);
            const auto effectId = kPostEffectCatalog[descriptor].specializationId;
            q.*kPostEffectCatalog[descriptor].enabledFlag = true;
            unsigned effective = mask;
            for (unsigned i = 0; i < ids.size(); ++i)
                if (effectId == ids[i]) effective |= 1U << i;
            const bool conflict = std::popcount(effective) > 1;
            bool expected = !conflict && oldAvailability(effectId);
            for (unsigned i = 0; i < ids.size(); ++i)
                if ((effective & (1U << i)) && !built[i]) expected = false;
            bool accepted = true;
            try { q.validateProductionPolicy(); }
            catch (const std::invalid_argument& e) {
                accepted = false;
                if (conflict) check(std::string_view(e.what()).find("cannot be combined") != std::string_view::npos,
                                    "policy_conflict_precedes_availability");
            }
            check(accepted == expected, "policy_independent_oracle");
        }
    }
    auto invalid = requested(0);
#define INVALID_ENUM(field, type) do { auto q = invalid; q.field = static_cast<type>(255); \
    bool rejected = false; try { q.validateProductionPolicy(); } \
    catch (const std::invalid_argument&) { rejected = true; } \
    check(rejected, "inactive_invalid_enum"); } while (false)
    INVALID_ENUM(colorVisionImplementation, ColorVisionImplementation);
    INVALID_ENUM(colorInvertImplementation, ColorInvertImplementation);
    INVALID_ENUM(duotoneImplementation, DuotoneImplementation);
    INVALID_ENUM(bleachBypassImplementation, BleachBypassImplementation);
#undef INVALID_ENUM
}
#endif
} // namespace

int main() {
    check(findPostEffectById(3U) == nullptr, "reserved_specialization_unregistered");
    check(makePostSpecializationValues(RenderQuality{}, false)[3] == 0U, "reserved_specialization_zero");
    check(kPostEffectCatalog.size() == 67U && findPostEffectById(4U)->specializationId == 4U,
          "stable_specialization_gap");
    check(kOptionalPostModules.size() == ids.size(), "registry_metadata_size");
    for (unsigned i = 0; i < ids.size(); ++i) {
        check(kOptionalPostModules[i].specializationId == ids[i] &&
              kOptionalPostModules[i].built == built[i] &&
              findPostEffectById(ids[i])->enabledFlag == flags[i], "registry_metadata_row");
    }
    for (unsigned mask = 0; mask < 16; ++mask) {
        auto q = requested(mask);
        check(selectedOptionalPostModuleCount(q) == static_cast<std::size_t>(std::popcount(mask)), "requested_count_including_unbuilt");
        for (const auto& effect : kPostEffectCatalog) {
            check(isPostEffectAvailable(effect) == oldAvailability(effect.specializationId), "availability_oracle");
            auto other = q;
            if (effect.specializationId != 29 &&
                effect.specializationId != 47 && effect.specializationId != 48 && effect.specializationId != 52) {
                other.*effect.enabledFlag = true;
                check(selectedOptionalPostModuleCount(other) == static_cast<std::size_t>(std::popcount(mask)), "other_flags_excluded");
            }
        }
    }
    recipes();
#ifdef TEST_REAL_POLICY
    policy();
#endif
}
