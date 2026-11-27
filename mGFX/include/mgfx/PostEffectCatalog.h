// mgfx/PostEffectCatalog.h — authoritative registry for specialization-gated
// full-screen post effects.
//
// Why this exists:
//   The post shader exposes a dense bank of specialization constants. Historically
//   three separate lists had to stay synchronized by hand: CLI aliases,
//   RenderQuality members, and VkSpecializationMapEntry offsets. This catalog is
//   the single host-side description of that ABI. Adding a new specialization-
//   gated post effect should require one descriptor here plus its shader/config
//   implementation, rather than another copy/paste branch in every consumer.
//
// Scope is deliberately narrow. Shadows, AO, SSR, volumetric fog, bloom and other
// independently scheduled/rendered passes remain under their dedicated owners.
#pragma once

#include "mgfx/RenderQuality.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#ifndef MGFX_ENABLE_DUOTONE_POST
#define MGFX_ENABLE_DUOTONE_POST 0
#endif
#ifndef MGFX_ENABLE_BLEACH_BYPASS_POST
#define MGFX_ENABLE_BLEACH_BYPASS_POST 0
#endif
#ifndef MGFX_ENABLE_COLOR_VISION_POST
#define MGFX_ENABLE_COLOR_VISION_POST 0
#endif
#ifndef MGFX_ENABLE_COLOR_INVERT_POST
#define MGFX_ENABLE_COLOR_INVERT_POST 0
#endif

namespace mgfx {

struct PostEffectDescriptor {
    std::uint32_t specializationId = 0;
    std::string_view name{};                 // canonical CLI/config spelling
    std::array<std::string_view, 2> aliases{};
    bool RenderQuality::* enabledFlag = nullptr;
    // Non-core descriptors retain their ABI/names. Actual admission also
    // considers explicitly built modules through isPostEffectAvailable().
    bool availableInCore = false;
    // Unclassified effects conservatively retain the presentation clock.
    bool mayReadPresentationTime = true;

    [[nodiscard]] constexpr bool matches(std::string_view token) const noexcept {
        if (token == name) return true;
        for (const auto alias : aliases) {
            if (!alias.empty() && token == alias) return true;
        }
        return false;
    }
};

// ABI slot span: ID 3 is reserved; subsequent IDs must not shift.
inline constexpr std::size_t kPostEffectSpecializationCount = 68;
inline constexpr std::uint32_t kPostSoftwareSrgbSpecializationId = 68;
inline constexpr std::uint32_t kPostStageSpecializationId = 69;
inline constexpr std::size_t kPostSpecializationCount = 70;

enum class PostStage : std::uint32_t { Direct = 0, Compose = 1, Resolve = 2 };

// Descriptors retain their shader IDs, including the reserved gap at ID 3.
inline constexpr std::array<PostEffectDescriptor, kPostEffectSpecializationCount - 1>
kPostEffectCatalog{{
    { 0,  "ssgi",                 {},                                      &RenderQuality::screenSpaceGlobalIlluminationEnabled },
    { 1,  "fxaa",                 {},                                      &RenderQuality::antialiasingFXAA, true, false },
    { 2,  "chromatic-aberration", {},                                      &RenderQuality::chromaticAberrationEnabled },
    { 4,  "lens-flares",          {},                                      &RenderQuality::lensFlaresEnabled },
    { 5,  "depth-of-field",       {"dof", {}},                            &RenderQuality::depthOfFieldEnabled },
    { 6,  "god-rays",             {},                                      &RenderQuality::godRaysEnabled },
    { 7,  "stylized-outlines",    {"outlines", {}},                       &RenderQuality::stylizedOutlinesEnabled },
    { 8,  "retro-crt",            {"crt", {}},                            &RenderQuality::retroCrtEnabled },
    { 9,  "kuwahara",             {"painterly", {}},                      &RenderQuality::kuwaharaFilterEnabled },
    { 10, "night-vision",         {"nvg", {}},                            &RenderQuality::nightVisionEnabled },
    // The scene mask is currently produced after early shading. Keep this
    // dormant until one coherent current-frame contact-shadow path is chosen.
    { 11, "contact-shadows",      {"sscs", {}},                           &RenderQuality::contactShadowsEnabled },
    { 12, "halation",             {"cinematic-halation", {}},             &RenderQuality::cinematicHalationEnabled },
    { 13, "color-grading",        {"cdl", {}},                            &RenderQuality::colorGradingEnabled, true, false },
    { 14, "scanner-vision",       {"scanner", {}},                        &RenderQuality::scannerVisionEnabled },
    { 15, "thermal-vision",       {},                                      &RenderQuality::thermalVisionEnabled },
    { 16, "digital-glitch",       {"glitch", {}},                         &RenderQuality::digitalGlitchEnabled },
    { 17, "vhs-distortion",       {"vhs", {}},                            &RenderQuality::vhsDistortionEnabled },
    { 18, "halftone",             {"comic-book", {}},                     &RenderQuality::halftoneEnabled },
    { 19, "pixelation",           {},                                      &RenderQuality::pixelationEnabled },
    { 20, "ascii-art",            {"ascii", {}},                          &RenderQuality::asciiArtEnabled },
    { 21, "radial-blur",          {},                                      &RenderQuality::radialBlurEnabled },
    { 22, "kaleidoscope",         {},                                      &RenderQuality::kaleidoscopeEnabled },
    { 23, "crosshatch",           {},                                      &RenderQuality::crosshatchEnabled },
    { 24, "heat-haze",            {},                                      &RenderQuality::heatHazeEnabled },
    { 25, "speed-lines",          {"anime-lines", {}},                    &RenderQuality::speedLinesEnabled },
    { 26, "lens-frost",           {"frost", {}},                          &RenderQuality::lensFrostEnabled },
    { 27, "film-damage",          {"damage", {}},                         &RenderQuality::filmDamageEnabled },
    { 28, "hologram",             {},                                      &RenderQuality::hologramEnabled },
    { 29, "color-blindness",      {"colorblind", {}},                     &RenderQuality::colorBlindnessEnabled, false, false },
    { 30, "blueprint",            {"blueprint-effect", {}},               &RenderQuality::blueprintEnabled },
    { 31, "dithering",            {"dither", {}},                         &RenderQuality::ditheringEnabled },
    { 32, "selective-color",      {"sincity", {}},                        &RenderQuality::selectiveColorEnabled },
    { 33, "synthwave",            {"outrun", {}},                         &RenderQuality::synthwaveEnabled },
    { 34, "fisheye",              {"barrel-distortion", {}},              &RenderQuality::fisheyeEnabled },
    { 35, "tv-static",            {"static", {}},                         &RenderQuality::tvStaticEnabled },
    { 36, "tilt-shift",           {"tiltshift", {}},                      &RenderQuality::tiltShiftEnabled },
    { 37, "stained-glass",        {"stainedglass", {}},                   &RenderQuality::stainedGlassEnabled },
    { 38, "matrix-rain",          {"matrixrain", {}},                     &RenderQuality::matrixRainEnabled },
    { 39, "pointillism",          {},                                      &RenderQuality::pointillismEnabled },
    { 40, "gameboy",              {},                                      &RenderQuality::gameboyEnabled },
    { 41, "cel-shading",          {"celshading", {}},                     &RenderQuality::celShadingEnabled },
    { 42, "watercolor",           {},                                      &RenderQuality::watercolorEnabled },
    { 43, "pop-art",              {"popart", {}},                         &RenderQuality::popArtEnabled },
    { 44, "pencil-sketch",        {"pencilsketch", {}},                   &RenderQuality::pencilSketchEnabled },
    { 45, "film-burn",            {"filmburn", {}},                       &RenderQuality::filmBurnEnabled },
    { 46, "swirl",                {"swirl-distortion", {}},               &RenderQuality::swirlEnabled },
    { 47, "color-invert",         {"negative", {}},                       &RenderQuality::colorInvertEnabled, false, false },
    { 48, "duotone",              {},                                      &RenderQuality::duotoneEnabled, false, false },
    { 49, "emboss",               {},                                      &RenderQuality::embossEnabled },
    { 50, "sobel",                {},                                      &RenderQuality::sobelEnabled },
    { 51, "orton",                {},                                      &RenderQuality::ortonEnabled },
    { 52, "bleach-bypass",        {"bleachbypass", {}},                   &RenderQuality::bleachBypassEnabled, false, false },
    { 53, "phosphor-mask",        {"phosphormask", {}},                   &RenderQuality::phosphorMaskEnabled },
    { 54, "infrared",             {"aerochrome", {}},                     &RenderQuality::infraredEnabled },
    { 55, "technicolor",          {"3strip", {}},                         &RenderQuality::technicolorEnabled },
    { 56, "drunk-vision",         {"drunkvision", {}},                    &RenderQuality::drunkVisionEnabled },
    { 57, "droste",               {},                                      &RenderQuality::drosteEnabled },
    { 58, "pixel-sort",           {"pixel-sorting", {}},                  &RenderQuality::pixelSortEnabled },
    { 59, "sepia",                {},                                      &RenderQuality::sepiaEnabled },
    { 60, "solarize",             {},                                      &RenderQuality::solarizeEnabled },
    { 61, "underwater",           {},                                      &RenderQuality::underwaterEnabled },
    { 62, "cctv",                 {},                                      &RenderQuality::cctvEnabled },
    { 63, "black-hole",           {},                                      &RenderQuality::blackHoleEnabled },
    { 64, "sharpening",           {"cas", {}},                            &RenderQuality::sharpeningEnabled, true, false },
    { 65, "lens-droplets",        {"raindrops", {}},                      &RenderQuality::lensDropletsEnabled },
    { 66, "caustics",             {},                                      &RenderQuality::causticsEnabled },
    { 67, "harmonic-field",       {"procedural-tunnel", "glsl-field"},   &RenderQuality::harmonicFieldEnabled },
}};

[[nodiscard]] consteval bool postEffectCatalogHasStableSpecializationIds() {
    for (std::size_t i = 0; i < kPostEffectCatalog.size(); ++i) {
        const auto expected = i < 3 ? i : i + 1;
        if (kPostEffectCatalog[i].specializationId != expected) return false;
        if (kPostEffectCatalog[i].name.empty() || kPostEffectCatalog[i].enabledFlag == nullptr) {
            return false;
        }
    }
    return true;
}

static_assert(postEffectCatalogHasStableSpecializationIds(),
              "post-effect catalog IDs must preserve the post.frag specialization ABI");
static_assert(kPostSoftwareSrgbSpecializationId == kPostEffectSpecializationCount);
static_assert(kPostStageSpecializationId == kPostSoftwareSrgbSpecializationId + 1);
static_assert(kPostSpecializationCount == kPostStageSpecializationId + 1);

struct OptionalPostModule {
    std::uint32_t specializationId;
    bool built;
};

// Selection flags remain in the catalog; this table only describes the
// separately built modules that can admit otherwise non-core effects.
inline constexpr auto kOptionalPostModules = std::to_array<OptionalPostModule>({
    {29U, MGFX_ENABLE_COLOR_VISION_POST != 0},
    {47U, MGFX_ENABLE_COLOR_INVERT_POST != 0},
    {48U, MGFX_ENABLE_DUOTONE_POST != 0},
    {52U, MGFX_ENABLE_BLEACH_BYPASS_POST != 0},
});

[[nodiscard]] constexpr const PostEffectDescriptor*
findPostEffectById(std::uint32_t id) noexcept {
    if (id == 3U || id >= kPostEffectSpecializationCount) return nullptr;
    return &kPostEffectCatalog[id < 3U ? id : id - 1U];
}

[[nodiscard]] consteval bool optionalPostModulesMatchCatalog() {
    for (std::size_t i = 0; i < kOptionalPostModules.size(); ++i) {
        const auto id = kOptionalPostModules[i].specializationId;
        if (id == 3U || id >= kPostEffectSpecializationCount) return false;
        const auto& effect = kPostEffectCatalog[id < 3U ? id : id - 1U];
        if (effect.availableInCore || effect.enabledFlag == nullptr) return false;
        for (std::size_t j = 0; j < i; ++j) {
            if (kOptionalPostModules[j].specializationId == id) return false;
        }
    }
    return true;
}

static_assert(optionalPostModulesMatchCatalog(),
              "optional post modules must identify distinct non-core catalog effects");

// uint32_t matches Vulkan's VkBool32 specialization representation, without
// imposing a Vulkan dependency on the catalog or its value consumers.
[[nodiscard]] constexpr std::array<std::uint32_t, kPostSpecializationCount>
makePostSpecializationValues(const RenderQuality& quality, bool softwareSrgbEncode,
                             PostStage stage = PostStage::Direct) noexcept {
    std::array<std::uint32_t, kPostSpecializationCount> values{};
    for (const auto& effect : kPostEffectCatalog) {
        values[effect.specializationId] = quality.*(effect.enabledFlag) ? 1U : 0U;
    }
    values[kPostSoftwareSrgbSpecializationId] = softwareSrgbEncode ? 1U : 0U;
    values[kPostStageSpecializationId] = static_cast<std::uint32_t>(stage);
    return values;
}

[[nodiscard]] constexpr const PostEffectDescriptor*
findPostEffect(std::string_view token) noexcept {
    for (const auto& effect : kPostEffectCatalog) {
        if (effect.matches(token)) return &effect;
    }
    return nullptr;
}

[[nodiscard]] constexpr bool
isPostEffectEnabled(const RenderQuality& quality, const PostEffectDescriptor& effect) noexcept {
    return effect.enabledFlag != nullptr && quality.*(effect.enabledFlag);
}

// Count even unbuilt selections so invalid combinations are rejected before
// the individual availability checks, regardless of the build configuration.
[[nodiscard]] constexpr std::size_t
selectedOptionalPostModuleCount(const RenderQuality& quality) noexcept {
    std::size_t count = 0;
    for (const auto& module : kOptionalPostModules) {
        if (isPostEffectEnabled(quality, *findPostEffectById(module.specializationId))) ++count;
    }
    return count;
}

// Optional effects stay distinct from the core catalog and are admitted only
// when their implementation is part of this build.
[[nodiscard]] constexpr bool
isPostEffectAvailable(const PostEffectDescriptor& effect) noexcept {
    if (effect.availableInCore) return true;
    for (const auto& module : kOptionalPostModules) {
        if (module.specializationId == effect.specializationId) return module.built;
    }
    return false;
}

[[nodiscard]] constexpr bool
selectedPostEffectsNeedPresentationTime(const RenderQuality& quality) noexcept {
    for (const auto& effect : kPostEffectCatalog) {
        if (effect.mayReadPresentationTime && isPostEffectEnabled(quality, effect)) return true;
    }
    return false;
}

constexpr void setPostEffectEnabled(RenderQuality& quality,
                                    const PostEffectDescriptor& effect,
                                    bool enabled) noexcept {
    if (effect.enabledFlag != nullptr) quality.*(effect.enabledFlag) = enabled;
}

} // namespace mgfx
