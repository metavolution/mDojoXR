#include "app/AppOptions.h"
#include "app/GraphicsQualityPolicy.h"
#include "app/QuestFoveationPolicy.h"
#include "app/QuestLaunchIntentDecoder.h"
#include "mgfx/PresentationPipelinePlan.h"
#include "mgfx/vk/XRDisplayRefresh.h"
#include "mgfx/vk/XRFixedFoveation.h"

#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>

namespace {

struct FakeExtra {
    bool present = false;
    bool isString = false;
    std::string value;
};

struct FakeExtraMap {
    std::unordered_map<std::string, FakeExtra> entries;

    void setString(const char* key, std::string value) {
        entries[key] = FakeExtra{.present = true, .isString = true, .value = std::move(value)};
    }

    void setNonStringPresent(const char* key) {
        entries[key] = FakeExtra{.present = true, .isString = false, .value = {}};
    }

    template <typename Callback>
    [[nodiscard]] mdojo::QuestExtraQueryStatus operator()(
        const char* extraName, std::size_t maxBytes, Callback&& cb) const noexcept {
        mdojo::QuestExtraQueryStatus status{};
        const auto it = entries.find(extraName);
        if (it == entries.end()) {
            cb(false, false, std::string_view{});
            return status;
        }
        const FakeExtra& entry = it->second;
        status.present = entry.present;
        status.isString = entry.isString;
        if (entry.present && entry.isString && entry.value.size() > maxBytes) {
            status.withinMaxBytes = false;
            cb(true, true, std::string_view{});
            return status;
        }
        cb(entry.present, entry.isString,
           entry.isString ? std::string_view(entry.value) : std::string_view{});
        return status;
    }
};

int gFailures = 0;

void expect(bool ok, const char* message) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++gFailures;
    }
}

}  // namespace

int main() {
    using namespace mdojo;
    using namespace mgfx;
    using namespace mgfx::vk;

    // 1. QuestFoveationMode parsing, names, and resolution.
    {
        struct Case {
            const char* token;
            QuestFoveationMode mode;
            XRFixedFoveationLevel level;
            bool dynamic;
        };
        const Case cases[] = {
            {"none", QuestFoveationMode::None, XRFixedFoveationLevel::None, false},
            {"low", QuestFoveationMode::Low, XRFixedFoveationLevel::Low, false},
            {"medium", QuestFoveationMode::Medium, XRFixedFoveationLevel::Medium, false},
            {"high", QuestFoveationMode::High, XRFixedFoveationLevel::High, false},
            {"dynamic", QuestFoveationMode::Dynamic, XRFixedFoveationLevel::High, true},
        };
        QuestFoveationMode parsed = QuestFoveationMode::Low;
        expect(parseQuestFoveationMode("off", parsed) && parsed == QuestFoveationMode::Off,
               "parseQuestFoveationMode should decode off");
        expect(questFoveationModeName(QuestFoveationMode::Off) == "off",
               "questFoveationModeName(Off) mismatch");
        expect(!parseQuestFoveationMode("ultra", parsed),
               "parseQuestFoveationMode must reject unknown mode");

        auto gfxDirect4 = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High);
        gfxDirect4.room01sRecipe = Room01sRenderRecipe::Direct4;
        const auto offPlan = resolveQuestFoveationPlan(
            QuestFoveationMode::Off, "room02s1",
            gfxDirect4, QuestEyeResolution::Quest3Panel, 1.0f, 1.0f);
        expect(offPlan.mode == QuestFoveationMode::Off && !offPlan.fixedFoveation.has_value() &&
                   offPlan.fragmentDensityRequest.backend == FragmentDensityBackend::Existing,
               "Off foveation must leave FragmentDensityBackend::Existing with no request");

        for (const auto& c : cases) {
            expect(parseQuestFoveationMode(c.token, parsed) && parsed == c.mode,
                   "parseQuestFoveationMode failed valid token");
            expect(questFoveationModeName(c.mode) == c.token,
                   "questFoveationModeName mismatch");
            const auto plan = resolveQuestFoveationPlan(
                c.mode, "room02s1",
                gfxDirect4, QuestEyeResolution::Quest3Panel, 1.0f, 1.0f);
            expect(plan.fragmentDensityRequest.backend == FragmentDensityBackend::FragmentDensityMap &&
                       plan.fragmentDensityRequest.deferredMapViews,
                   "active Quest foveation mode must request deferred FragmentDensityMap");
            expect(plan.fixedFoveation.has_value() &&
                       validXRFixedFoveationRequest(*plan.fixedFoveation) &&
                       plan.fixedFoveation->level == c.level &&
                       plan.fixedFoveation->dynamic == c.dynamic &&
                       plan.fixedFoveation->mapFormat == VK_FORMAT_R8G8_UNORM,
                   "resolved XRFixedFoveationRequest mismatch");
        }

        // Low detail must throw on active foveation.
        bool rejectedLowDetail = false;
        try {
            auto gfxLow = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::Low);
            gfxLow.room01sRecipe = Room01sRenderRecipe::Direct2;
            (void)resolveQuestFoveationPlan(
                QuestFoveationMode::Dynamic, "room02s1",
                gfxLow, QuestEyeResolution::Quest3Panel, 1.0f, 1.0f);
        } catch (const std::invalid_argument&) {
            rejectedLowDetail = true;
        }
        expect(rejectedLowDetail, "active foveation must reject Low detail");
    }

    // 2. XRFixedFoveationRequest validation + level names.
    {
        for (const auto lvl : {XRFixedFoveationLevel::None, XRFixedFoveationLevel::Low,
                               XRFixedFoveationLevel::Medium, XRFixedFoveationLevel::High}) {
            expect(validXRFixedFoveationRequest({lvl, VK_FORMAT_R8G8_UNORM, false}),
                   "static XRFixedFoveationRequest must validate");
            expect(validXRFixedFoveationRequest({lvl, VK_FORMAT_R8G8_UNORM, true}),
                   "dynamic XRFixedFoveationRequest must validate");
            expect(!validXRFixedFoveationRequest({lvl, VK_FORMAT_UNDEFINED, false}),
                   "XRFixedFoveationRequest with undefined map format must fail validation");
        }
        expect(std::string_view(xrFixedFoveationLevelName(XRFixedFoveationLevel::Medium)) == "medium",
               "xrFixedFoveationLevelName(Medium)");
        expect(std::string_view(xrFixedFoveationLevelName(XRFixedFoveationLevel::High)) == "high",
               "xrFixedFoveationLevelName(High)");
    }

    // 3. validXRDisplayRefreshRequest ({0, 72, 80, 90, 120}).
    {
        for (const float okHz : {0.0f, 72.0f, 80.0f, 90.0f, 120.0f}) {
            expect(validXRDisplayRefreshRequest(okHz),
                   "supported XR refresh rate must validate");
        }
        for (const float badHz : {-1.0f, 60.0f, 75.0f, 144.0f,
                                  std::numeric_limits<float>::quiet_NaN(),
                                  std::numeric_limits<float>::infinity()}) {
            expect(!validXRDisplayRefreshRequest(badHz),
                   "unsupported or non-finite XR refresh rate must be rejected");
        }
    }

    // 4. Unified multiview (viewMask = 0x3u) + fragmentDensityMap = true in PresentationPipelinePlan.
    {
        PresentationPathPlan directPlan{};
        directPlan.path = PresentationPath::DirectForward;
        directPlan.requestedPath = PresentationPath::DirectForward;
        directPlan.samples = 4u;
        directPlan.requestedSamples = 4u;
        const auto unified = resolvePresentationPipelinePlan(
            directPlan, VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_D32_SFLOAT,
            /*fragmentDensityMap=*/true, /*directViewMask=*/0x3u);
        expect(unified.directOutput && unified.scene.fragmentDensityMap &&
                   unified.scene.viewMask == 0x3u &&
                   unified.scene.samples == VK_SAMPLE_COUNT_4_BIT &&
                   unified.translucent.fragmentDensityMap &&
                   unified.translucent.viewMask == 0x3u,
               "DirectForward plan must unify viewMask = 0x3u with fragmentDensityMap = true");

        bool invalidMaskRejected = false;
        try {
            (void)resolvePresentationPipelinePlan(
                directPlan, VK_FORMAT_R16G16B16A16_SFLOAT,
                VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_D32_SFLOAT, true, 0x1u);
        } catch (const std::invalid_argument&) {
            invalidMaskRejected = true;
        }
        expect(invalidMaskRejected, "DirectForward must reject non-stereo viewMask 0x1u");

        PresentationPathPlan compositePlan{};
        compositePlan.path = PresentationPath::HdrComposite;
        compositePlan.samples = 4u;
        bool compositeFdmRejected = false;
        try {
            (void)resolvePresentationPipelinePlan(
                compositePlan, VK_FORMAT_R16G16B16A16_SFLOAT,
                VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_D32_SFLOAT, true, 0u);
        } catch (const std::invalid_argument&) {
            compositeFdmRejected = true;
        }
        expect(compositeFdmRejected, "HdrComposite must continue rejecting fragmentDensityMap");
    }

    // 5. QuestLaunchIntentDecoder xrFoveation & xrRefreshHz.
    {
        FakeExtraMap map;
        map.setString(kQuestXrFoveationIntentExtra, "dynamic");
        map.setString(kQuestXrRefreshHzIntentExtra, "72");
        const auto prefs = decodeQuestLaunchPreferences(map);
        expect(!prefs.invalidXrFoveation && prefs.xrFoveation == QuestFoveationMode::Dynamic,
               "intent decoder should accept xrFoveation=dynamic");
        expect(!prefs.invalidXrRefreshHz && prefs.xrRefreshHz == 72.0f,
               "intent decoder should accept xrRefreshHz=72");

        FakeExtraMap medMap;
        medMap.setString(kQuestXrFoveationIntentExtra, "medium");
        medMap.setString(kQuestXrRefreshHzIntentExtra, "120");
        const auto medPrefs = decodeQuestLaunchPreferences(medMap);
        expect(!medPrefs.invalidXrFoveation && medPrefs.xrFoveation == QuestFoveationMode::Medium,
               "intent decoder should accept xrFoveation=medium");
        expect(!medPrefs.invalidXrRefreshHz && medPrefs.xrRefreshHz == 120.0f,
               "intent decoder should accept xrRefreshHz=120");

        FakeExtraMap badMap;
        badMap.setString(kQuestXrFoveationIntentExtra, "invalid-lvl");
        badMap.setString(kQuestXrRefreshHzIntentExtra, "60");
        const auto badPrefs = decodeQuestLaunchPreferences(badMap);
        expect(badPrefs.invalidXrFoveation, "invalid xrFoveation must flag invalidXrFoveation");
        expect(badPrefs.invalidXrRefreshHz, "unsupported xrRefreshHz=60 must flag invalidXrRefreshHz");
    }

    // 6. Default AppOptions invariant (capture / regression compatibility).
    {
        AppOptions defaults{};
        expect(defaults.questFoveation == QuestFoveationMode::Off,
               "AppOptions::questFoveation must default to Off");
        expect(defaults.questDisplayRefreshHz == 0.0f,
               "AppOptions::questDisplayRefreshHz must default to 0.0f");
        expect(defaults.pipelineCachePath.empty(),
               "AppOptions::pipelineCachePath must default to empty");
    }

    if (gFailures != 0) return 1;
    std::printf("quest foveation multiview contract OK\n");
    return 0;
}
