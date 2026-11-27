#include "mgfx/PostProcessFrameIntent.h"
#include "mgfx/PostProcessOwnership.h"
#include "mgfx/PostProcessShaderRecipe.h"
#include "mgfx/pbr/PostProcessUniformPacker.h"

#include <limits>
#include <stdexcept>

namespace {

void require(bool condition) {
    if (!condition) throw std::runtime_error("color-vision frame intent check failed");
}

} // namespace

int main() {
    using namespace mgfx;
    RenderQuality quality{};
    quality.colorBlindnessEnabled = true;
    quality.colorVisionImplementation = ColorVisionImplementation::DisplayRgbMatrix;

    PostProcessConfig baseline{};
    baseline.colorBlindnessType = 2;
    baseline.colorBlindnessStrength = 0.4f;
    baseline.exposure = 1.75f;
    PostProcessFrameIntent intent{};
    require(intent.valid());
    auto resolved = intent.resolve(baseline);
    require(resolved.colorBlindnessType == 2 && resolved.colorBlindnessStrength == 0.4f);
    require(resolved.exposure == 1.75f);

    // Each field can be independently overridden, including an explicit zero.
    intent.colorBlindnessType = 0;
    resolved = intent.resolve(baseline);
    require(intent.valid() && resolved.colorBlindnessType == 0 && resolved.colorBlindnessStrength == 0.4f);
    auto packed = pbr::packPostProcessSettingsBlock(quality, resolved, 0.0f);
    require(packed.colorBlindnessType == 0 && packed.colorBlindnessStrength == 0.0f);
    intent.colorBlindnessType.reset();
    intent.colorBlindnessStrength = 0.0f;
    resolved = intent.resolve(baseline);
    require(intent.valid() && resolved.colorBlindnessType == 2 && resolved.colorBlindnessStrength == 0.0f);
    packed = pbr::packPostProcessSettingsBlock(quality, resolved, 0.0f);
    require(packed.colorBlindnessType == 2 && packed.colorBlindnessStrength == 0.0f);
    require((pbr::computePostProcessActiveGroupMask(packed) & pbr::kPostGroupDisplayStylization) == 0);

    intent.colorBlindnessStrength = 0.75f;
    for (int type : {0, 1, 2, 3}) {
        intent.colorBlindnessType = type;
        require(intent.valid());
        resolved = intent.resolve(baseline);
        packed = pbr::packPostProcessSettingsBlock(quality, resolved, 0.0f);
        require(resolved.colorBlindnessType == type && resolved.colorBlindnessStrength == 0.75f);
        require(packed.colorBlindnessType == type && packed.colorBlindnessStrength == (type == 0 ? 0.0f : 0.75f));
    }
    for (int type : {-1, 4, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()}) {
        intent.colorBlindnessType = type;
        require(!intent.valid());
    }
    intent.colorBlindnessType = 1;
    for (float strength : {std::numeric_limits<float>::quiet_NaN(),
                           std::numeric_limits<float>::infinity(),
                           -std::numeric_limits<float>::infinity()}) {
        intent.colorBlindnessStrength = strength;
        require(!intent.valid());
    }
    intent.colorBlindnessStrength = -0.5f;
    require(intent.valid());
    resolved = intent.resolve(baseline);
    require(resolved.colorBlindnessStrength == -0.5f);
    require(pbr::packPostProcessSettingsBlock(quality, resolved, 0.0f).colorBlindnessStrength == 0.0f);
    intent.colorBlindnessStrength = 1.5f;
    require(intent.valid());
    resolved = intent.resolve(baseline);
    require(resolved.colorBlindnessStrength == 1.5f);
    // The packer leaves positive strengths intact; the shader saturates the blend.
    require(pbr::packPostProcessSettingsBlock(quality, resolved, 0.0f).colorBlindnessStrength == 1.5f);
    require(baseline.colorBlindnessType == 2 && baseline.colorBlindnessStrength == 0.4f && baseline.exposure == 1.75f);

    // A resolved value is a family snapshot even if both inputs change later.
    const auto snapshot = intent.resolve(baseline);
    const auto before = pbr::packPostProcessSettingsBlock(quality, snapshot, 0.0f);
    intent.colorBlindnessType = 3;
    intent.colorBlindnessStrength = 0.2f;
    baseline.colorBlindnessType = 0;
    baseline.colorBlindnessStrength = 0.9f;
    const auto after = pbr::packPostProcessSettingsBlock(quality, snapshot, 0.0f);
    const auto next = pbr::packPostProcessSettingsBlock(quality, intent.resolve(baseline), 0.0f);
    require(before.colorBlindnessType == 1 && before.colorBlindnessStrength == 1.5f);
    require(after.colorBlindnessType == before.colorBlindnessType && after.colorBlindnessStrength == before.colorBlindnessStrength);
    require(next.colorBlindnessType == 3 && next.colorBlindnessStrength == 0.2f);
    intent.colorBlindnessType.reset();
    intent.colorBlindnessStrength.reset();
    resolved = intent.resolve(baseline);
    require(resolved.colorBlindnessType == 0 && resolved.colorBlindnessStrength == 0.9f);

    // An intent cannot activate an effect absent from construction quality.
    quality.colorBlindnessEnabled = false;
    intent.colorBlindnessType = 3;
    intent.colorBlindnessStrength = 1.0f;
    packed = pbr::packPostProcessSettingsBlock(quality, intent.resolve(baseline), 0.0f);
    require(packed.colorBlindnessType == 0 && packed.colorBlindnessStrength == 0.0f);
    require((pbr::computePostProcessActiveGroupMask(packed) & pbr::kPostGroupDisplayStylization) == 0);
    require(!resolvePostProcessOwnership(quality).colorVision &&
            postProcessFragmentShader(quality, PostStage::Direct, false) == "shaders/post.frag.spv");
}
