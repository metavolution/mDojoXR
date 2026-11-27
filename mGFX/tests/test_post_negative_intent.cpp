#include "mgfx/PostProcessFrameIntent.h"
#include "mgfx/PostProcessOwnership.h"
#include "mgfx/PostProcessShaderRecipe.h"
#include "mgfx/PostProcessTimeObservation.h"
#include "mgfx/pbr/PostProcessUniformPacker.h"

#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

void checkOverride(std::string_view only) {
    using namespace mgfx;
    PostProcessConfig baseline{};
    baseline.colorInvertStrength = 0.4f;
    baseline.exposure = 1.75f;
    PostProcessFrameIntent intent{};
    if (only == "positive") {
        intent.colorInvertStrength = 0.75f;
        require(intent.resolve(baseline).colorInvertStrength == 0.75f, "positive override");
        return;
    }
    if (only == "zero") {
        intent.colorInvertStrength = 0.0f;
        require(intent.resolve(baseline).colorInvertStrength == 0.0f, "explicit zero override");
        return;
    }
    if (only == "finite") {
        intent.colorInvertStrength = std::numeric_limits<float>::quiet_NaN();
        require(!intent.valid(), "nonfinite override rejected");
        return;
    }
    require(intent.valid(), "empty intent valid");
    auto resolved = intent.resolve(baseline);
    require(resolved.colorInvertStrength == 0.4f && resolved.exposure == 1.75f, "empty inherits baseline");
    for (float bad : {std::numeric_limits<float>::quiet_NaN(),
                      std::numeric_limits<float>::infinity(),
                      -std::numeric_limits<float>::infinity()}) {
        intent.colorInvertStrength = bad;
        require(!intent.valid(), "nonfinite override rejected");
    }
    RenderQuality quality{};
    for (const auto& effect : kPostEffectCatalog) setPostEffectEnabled(quality, effect, false);
    quality.colorInvertEnabled = true;
    intent.colorInvertStrength = 0.0f;
    resolved = intent.resolve(baseline);
    require(intent.valid() && resolved.colorInvertStrength == 0.0f, "explicit zero override");
    auto packed = pbr::packPostProcessSettingsBlock(quality, resolved, 0.0f);
    require(packed.colorInvertStrength == 0.0f &&
            !(pbr::computePostProcessActiveGroupMask(packed) & pbr::kPostGroupDisplayStylization),
            "zero clears active group");
    intent.colorInvertStrength = -0.5f;
    resolved = intent.resolve(baseline);
    require(intent.valid() && resolved.colorInvertStrength == -0.5f, "negative override retained");
    require(pbr::packPostProcessSettingsBlock(quality, resolved, 0).colorInvertStrength == 0.0f,
            "negative strength gated");
    intent.colorInvertStrength = 1.5f;
    resolved = intent.resolve(baseline);
    require(intent.valid() && resolved.colorInvertStrength == 1.5f, "positive override");
    packed = pbr::packPostProcessSettingsBlock(quality, resolved, 0);
    require(packed.colorInvertStrength == 1.5f &&
            (pbr::computePostProcessActiveGroupMask(packed) & pbr::kPostGroupDisplayStylization),
            "positive strength packed and active");
    require(baseline.colorInvertStrength == 0.4f && baseline.exposure == 1.75f,
            "baseline unchanged");
    const auto snapshot = resolved;
    intent.colorInvertStrength = 0.2f;
    baseline.colorInvertStrength = 0.9f;
    require(snapshot.colorInvertStrength == 1.5f &&
            pbr::packPostProcessSettingsBlock(quality, snapshot, 0).colorInvertStrength == 1.5f &&
            intent.resolve(baseline).colorInvertStrength == 0.2f, "snapshot immutable");
    intent.colorInvertStrength.reset();
    require(intent.resolve(baseline).colorInvertStrength == 0.9f, "reset inherits new baseline");

    for (const auto implementation : {ColorInvertImplementation::LinearRgb, ColorInvertImplementation::DisplayRgb}) {
        quality.colorInvertImplementation = implementation;
        const auto ownership = resolvePostProcessOwnership(quality);
        const auto recipe = postProcessFragmentShader(quality, PostStage::Direct, false);
        const auto expected = implementation == ColorInvertImplementation::LinearRgb
            ? "shaders/post.frag.MGFX_ENABLE_COLOR_INVERT_POST_1.spv"
            : "shaders/post.frag.MGFX_ENABLE_COLOR_INVERT_POST_1.MGFX_POST_COLORINVERT_DISPLAY_1.spv";
        require(ownership.colorInvert && ownership.colorInvertImplementation == implementation && recipe == expected,
                "owned implementation recipe");
        require(!selectedPostEffectsNeedPresentationTime(quality) &&
                !requiresPostProcessTime(selectedPostEffectsNeedPresentationTime(quality), {true, false}),
                "negative does not demand time");
        for (float strength : {0.0f, 0.7f, 2.0f}) {
            intent.colorInvertStrength = strength;
            (void)intent.resolve(baseline);
            require(resolvePostProcessOwnership(quality).colorInvertImplementation == ownership.colorInvertImplementation &&
                    postProcessFragmentShader(quality, PostStage::Direct, false) == recipe,
                    "intent does not alter ownership or recipe");
        }
    }
    quality.colorInvertEnabled = false;
    intent.colorInvertStrength = 1.0f;
    packed = pbr::packPostProcessSettingsBlock(quality, intent.resolve(baseline), 0);
    require(packed.colorInvertStrength == 0 &&
            !(pbr::computePostProcessActiveGroupMask(packed) & pbr::kPostGroupDisplayStylization),
            "unowned effect cannot activate");
    require(!resolvePostProcessOwnership(quality).colorInvert &&
            resolvePostProcessOwnership(quality).colorInvertImplementation == ColorInvertImplementation::LinearRgb &&
            postProcessFragmentShader(quality, PostStage::Direct, false) == "shaders/post.frag.spv",
            "unowned recipe remains unchanged");
}
}
int main(int argc, char** argv) {
    checkOverride(argc == 2 ? std::string_view(argv[1]) : std::string_view{});
}
