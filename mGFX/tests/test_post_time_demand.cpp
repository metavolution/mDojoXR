#include "mgfx/PostEffectCatalog.h"
#include "mgfx/PostProcessFrameIntent.h"
#include "mgfx/PostProcessTimeObservation.h"
#include "mgfx/pbr/PostProcessUniformPacker.h"
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>

namespace mgfx {
namespace vk { struct FrameContext { std::uint32_t frameIndex = 0; double totalSeconds = 0; }; }
struct PresentationResourceKey { std::uint32_t frame, view; };
struct FrameViewContext { std::uint32_t resourceViewSlot = 0; PostProcessTimeObservation postTime{}; int fog = 0; };
int resolveViewFogMode(const vk::FrameContext&, const FrameViewContext& view) { return view.fog; }
struct Sink {
    std::array<pbr::PostProcessSettingsUBO, 2> settings{};
    std::array<bool, 2> exposure{};
    std::array<float, 2> min{}, max{};
    std::array<bool, 2> exposureValid{};
    unsigned frames = 0;
    void beginFrame(std::uint32_t) { ++frames; }
    void prepareView(PresentationResourceKey key, const FrameViewContext&,
                     const pbr::PostProcessPushConstantBlock&, const pbr::PostProcessSettingsUBO& value) {
        settings.at(key.view) = value;
    }
    void recordExposureInputs(PresentationResourceKey key, bool enabled, float lo, float hi, bool valid) {
        exposure.at(key.view) = enabled; min.at(key.view) = lo; max.at(key.view) = hi; exposureValid.at(key.view) = valid;
    }
};
struct PostProcessPipeline {
    Sink* m_postProcessPass;
    bool m_postEffectsNeedTime = false;
    bool m_autoExposurePass = false;
    PostProcessConfig m_runtimeSettings{};
    RenderQuality quality{};
    void validateCompositionFamily(const vk::FrameContext&, std::span<const FrameViewContext>) {}
    pbr::PostProcessPushConstantBlock resolvePushConstants() { return {}; }
    pbr::PostProcessSettingsUBO resolveSettingsUBO(float time) {
        return pbr::packPostProcessSettingsBlock(quality, m_runtimeSettings, time);
    }
    bool autoExposureEnabled() const { return false; }
    void prepareCompositionFamily(const vk::FrameContext&, std::span<const FrameViewContext>);
};
#include "post_time_composition.inc"
}

int main() {
    using namespace mgfx;
    constexpr PostProcessTimeObservation unknown{};
    static_assert(!unknown.known && requiresPostProcessTime(false, unknown));
    static_assert(requiresPostProcessTime(true, {true, false}));
    static_assert(!requiresPostProcessTime(false, {true, false}));
    static_assert(PostEffectDescriptor{}.mayReadPresentationTime);
    const auto tiny = std::numeric_limits<float>::denorm_min();
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto inf = std::numeric_limits<float>::infinity();
    assert(!observePostProcessWeatherTime(0, 0, 0.01f).animated);
    assert(observePostProcessWeatherTime(0, 0, std::nextafter(0.01f, 1.0f)).animated);
    assert(observePostProcessWeatherTime(tiny, 0, 0).animated);
    assert(observePostProcessWeatherTime(0, tiny, 0).animated);
    assert(!observePostProcessWeatherTime(-1, -1, -1).animated);
    assert(observePostProcessWeatherTime(0, 0, 2).animated);
    for (float bad : {nan, inf, -inf}) {
        assert(!observePostProcessWeatherTime(bad, 0, 0).known);
        assert(!observePostProcessWeatherTime(0, bad, 0).known);
        assert(!observePostProcessWeatherTime(0, 0, bad).known);
    }
    RenderQuality quality{};
    for (const auto& effect : kPostEffectCatalog) setPostEffectEnabled(quality, effect, false);
    assert(!selectedPostEffectsNeedPresentationTime(quality));
    for (const auto& effect : kPostEffectCatalog) {
        const bool timeless = effect.specializationId == 1 || effect.specializationId == 13 ||
            effect.specializationId == 29 || effect.specializationId == 47 || effect.specializationId == 48 ||
            effect.specializationId == 52 || effect.specializationId == 64;
        assert(effect.mayReadPresentationTime == !timeless);
        setPostEffectEnabled(quality, effect, true);
        assert(selectedPostEffectsNeedPresentationTime(quality) == !timeless);
        setPostEffectEnabled(quality, effect, false);
    }
    PostProcessConfig config{};
    for (float bad : {nan, inf, -inf}) assert(pbr::packPostProcessSettingsBlock(quality, config, bad).time == 0.0f);
    assert(pbr::packPostProcessSettingsBlock(quality, config, 4.5f).time == 4.5f);
    Sink sink; PostProcessPipeline pipeline{&sink};
    pipeline.m_runtimeSettings.autoExposureMinLogLum = -8.0f;
    pipeline.m_runtimeSettings.autoExposureMaxLogLum = 3.0f;
    std::array<FrameViewContext, 2> views{};
    views[0].postTime = observePostProcessWeatherTime(0, 0, 0);
    views[0].fog = 1;
    views[1].resourceViewSlot = 1; views[1].postTime = observePostProcessWeatherTime(tiny, 0, 0); views[1].fog = 2;
    vk::FrameContext frame{0, 4.5};
    pipeline.prepareCompositionFamily(frame, views);
    assert(sink.settings[0].time == 0 && sink.settings[1].time == 4.5f);
    assert(sink.settings[0].fogMode == 1 && sink.settings[1].fogMode == 2);
    assert(!sink.exposure[0] && !sink.exposure[1] && sink.min[0] == -8 && sink.max[1] == 3 && sink.exposureValid[0]);
    views[0].postTime = {}; views[1].postTime = observePostProcessWeatherTime(0, 0, 0);
    frame.totalSeconds = 5.0; pipeline.prepareCompositionFamily(frame, views);
    assert(sink.settings[0].time == 5 && sink.settings[1].time == 0);
    views[0].postTime = views[1].postTime; pipeline.m_postEffectsNeedTime = true;
    frame.totalSeconds = 6.0; pipeline.prepareCompositionFamily(frame, views);
    assert(sink.settings[0].time == 6 && sink.settings[1].time == 6);

    // The actual composition-family body publishes one resolved preview to both
    // eyes. A later intent/baseline edit cannot alter either prepared buffer.
    PostProcessConfig baseline{};
    baseline.colorBlindnessType = 2;
    baseline.colorBlindnessStrength = 0.6f;
    PostProcessFrameIntent intent{};
    intent.colorBlindnessType = 3;
    intent.colorBlindnessStrength = 0.25f;
    pipeline.quality.colorBlindnessEnabled = true;
    pipeline.m_runtimeSettings = intent.resolve(baseline);
    pipeline.m_postEffectsNeedTime = false;
    pipeline.prepareCompositionFamily(frame, views);
    baseline.colorBlindnessType = 1;
    intent.colorBlindnessType = 0;
    for (const auto& settings : sink.settings) {
        assert(settings.colorBlindnessType == 3 && settings.colorBlindnessStrength == 0.25f);
        assert(settings.time == 0.0f);
    }
    pipeline.m_runtimeSettings = intent.resolve(baseline);
    pipeline.prepareCompositionFamily(frame, views);
    for (const auto& settings : sink.settings) {
        assert(settings.colorBlindnessType == 0 && settings.colorBlindnessStrength == 0.0f);
        assert((pbr::computePostProcessActiveGroupMask(settings) & pbr::kPostGroupDisplayStylization) == 0);
    }
    intent = {};
    pipeline.m_runtimeSettings = intent.resolve(baseline);
    pipeline.prepareCompositionFamily(frame, views);
    for (const auto& settings : sink.settings)
        assert(settings.colorBlindnessType == 1 && settings.colorBlindnessStrength == 0.6f);

    // A scalar negative override is copied once for the presentation family;
    // it cannot change baseline configuration or the construction-owned recipe.
    baseline.colorInvertStrength = 0.8f;
    intent = {};
    intent.colorInvertStrength = 0.25f;
    pipeline.quality.colorBlindnessEnabled = false;
    pipeline.quality.colorInvertEnabled = true;
    pipeline.m_runtimeSettings = intent.resolve(baseline);
    pipeline.prepareCompositionFamily(frame, views);
    intent.colorInvertStrength = 0.9f;
    baseline.colorInvertStrength = 0.7f;
    for (const auto& settings : sink.settings) {
        assert(settings.colorInvertStrength == 0.25f && settings.time == 0.0f);
        assert((pbr::computePostProcessActiveGroupMask(settings) & pbr::kPostGroupDisplayStylization) != 0);
    }
    intent.colorInvertStrength = 0.0f;
    pipeline.m_runtimeSettings = intent.resolve(baseline);
    pipeline.prepareCompositionFamily(frame, views);
    for (const auto& settings : sink.settings) {
        assert(settings.colorInvertStrength == 0.0f);
        assert((pbr::computePostProcessActiveGroupMask(settings) & pbr::kPostGroupDisplayStylization) == 0);
    }
    assert(baseline.colorInvertStrength == 0.7f);
    intent.colorInvertStrength.reset();
    pipeline.m_runtimeSettings = intent.resolve(baseline);
    pipeline.prepareCompositionFamily(frame, views);
    for (const auto& settings : sink.settings)
        assert(settings.colorInvertStrength == 0.7f && settings.time == 0.0f);
    pipeline.quality.colorInvertEnabled = false;
    intent.colorInvertStrength = 1.0f;
    pipeline.m_runtimeSettings = intent.resolve(baseline);
    pipeline.prepareCompositionFamily(frame, views);
    for (const auto& settings : sink.settings)
        assert(settings.colorInvertStrength == 0.0f);
}
