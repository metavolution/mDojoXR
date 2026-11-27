#include "app/AppOptions.h"
#include "app/GraphicsQualityPolicy.h"
#include "app/QuestAdaptiveRefreshPolicy.h"
#include "app/QuestEyeResolutionPolicy.h"
#include "app/QuestFoveationPolicy.h"
#include "app/QuestLaunchIntentDecoder.h"
#include "app/XRDisplayRefreshJson.h"
#include "assets/DojoAssetIdentity.h"

#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace {

#define CHECK(expr)                                                               \
    do {                                                                          \
        if (!(expr)) {                                                            \
            throw std::runtime_error(std::string("CHECK failed: ") + #expr);      \
        }                                                                         \
    } while (false)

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

mdojo::AppOptions parseArgs(std::initializer_list<const char*> args) {
    std::vector<char*> argv;
    std::vector<std::string> storage;
    storage.emplace_back("mdojoxr");
    for (const char* a : args) storage.emplace_back(a);
    for (std::string& s : storage) argv.push_back(s.data());
    return mdojo::parseOptions(static_cast<int>(argv.size()), argv.data());
}

void testRoomTierClassification() {
    using mdojo::QuestAdaptiveRefreshTier;
    using mdojo::classifyQuestAdaptiveRefreshTier;

    // Fast (<7 ms) Room01s / Room02s* / Proc2A / Proc2B2 / L02 fast courts -> 120 Hz.
    CHECK(classifyQuestAdaptiveRefreshTier(mdojo::kDojoRoom01sAssetPath) ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("room01s") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("room02s") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("room02s2") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2a://room03a/default") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2a://room03m/panel-study-v1") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2a://room03s2/default") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2a://room03x2/default") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2a://room04x1/default") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2b://room03b2/default") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2b://proc2b2-forest/default") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural://rooml0201/study") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0202") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0203") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0204") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2b://rooml0207/v1") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2B://rooml0210?world=forest&seed=42&density=1&tier=high") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0210") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0101") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0108") ==
          QuestAdaptiveRefreshTier::FastCourt120Hz);

    // Heavy Proc2B Sanctuary / Forest worlds -> 90 Hz + Dynamic FDM.
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2b://room03b/default") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2b://room04b1/default") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2b://room04b2/default") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2b://room04b3/default") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural://forest-lichtung/v1") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("proc2b-forest") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0205") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0206") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2b://rooml0208/v1") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural://rooml0209") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0209") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural://rooml0211") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0211") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("procedural2B://rooml0212?preset=cyan-grid&seed=42&density=1&tier=high") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0212") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0105") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
    CHECK(classifyQuestAdaptiveRefreshTier("rooml0109") ==
          QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);

    // Unknown rooms fall into conservative 90 Hz default.
    CHECK(classifyQuestAdaptiveRefreshTier("custom://unclassified-room") ==
          QuestAdaptiveRefreshTier::Default90Hz);
}

void testAdaptiveRefreshAndFoveationResolution() {
    using namespace mdojo;

    const auto mobileHighDirect2 = [] {
        auto g = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High);
        g.room01sRecipe = Room01sRenderRecipe::Direct2;
        return g;
    }();
    const auto mobileHighDirect4 = [] {
        auto g = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High);
        g.room01sRecipe = Room01sRenderRecipe::Direct4;
        return g;
    }();
    const auto mobileLow = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::Low);

    // Heavy Proc2B room -> 90 Hz + Dynamic when live capture inactive and panel unit scale.
    {
        const auto plan = resolveQuestAdaptiveRefreshPlan(
            "procedural2b://room03b/default",
            mobileHighDirect4,
            QuestFoveationMode::Off,
            false,
            false);
        CHECK(plan.tier == QuestAdaptiveRefreshTier::HeavySanctuaryForest90Hz);
        CHECK(plan.targetRefreshHz == 90.0f);
        CHECK(plan.effectiveRefreshHz == 90.0f);
        CHECK(!plan.refreshFallbackApplied);
        CHECK(plan.foveationMode == QuestFoveationMode::Dynamic);
        CHECK(plan.foveationEscalated);
    }

    // Fast Direct2 room -> 120 Hz + Low foveation.
    {
        const auto plan = resolveQuestAdaptiveRefreshPlan(
            kDojoRoom01sAssetPath,
            mobileHighDirect2,
            QuestFoveationMode::Off,
            false,
            false);
        CHECK(plan.tier == QuestAdaptiveRefreshTier::FastCourt120Hz);
        CHECK(plan.targetRefreshHz == 120.0f);
        CHECK(plan.effectiveRefreshHz == 120.0f);
        CHECK(!plan.refreshFallbackApplied);
        CHECK(plan.foveationMode == QuestFoveationMode::Low);
        CHECK(plan.foveationEscalated);
    }

    // Fast Direct4 room -> 120 Hz + Dynamic foveation.
    {
        const auto plan = resolveQuestAdaptiveRefreshPlan(
            "procedural2a://room03m/panel-study-v1",
            mobileHighDirect4,
            QuestFoveationMode::Off,
            false,
            false);
        CHECK(plan.tier == QuestAdaptiveRefreshTier::FastCourt120Hz);
        CHECK(plan.targetRefreshHz == 120.0f);
        CHECK(plan.effectiveRefreshHz == 120.0f);
        CHECK(plan.foveationMode == QuestFoveationMode::Dynamic);
        CHECK(plan.foveationEscalated);
    }

    // Supported-rates fallback: Quest hardware exposing only {72, 80, 90} falls back cleanly from 120 -> 90 Hz.
    {
        const float only90[] = {72.0f, 80.0f, 90.0f};
        const auto plan = resolveQuestAdaptiveRefreshPlan(
            kDojoRoom01sAssetPath,
            mobileHighDirect2,
            QuestFoveationMode::Off,
            false,
            false,
            QuestEyeResolution::RoomDefault,
            1.0f,
            1.0f,
            only90);
        CHECK(plan.targetRefreshHz == 120.0f);
        CHECK(plan.effectiveRefreshHz == 90.0f);
        CHECK(plan.refreshFallbackApplied);
        CHECK(plan.foveationMode == QuestFoveationMode::Low);
    }

    // Supported-rates exact match preserves 120 Hz.
    {
        const float with120[] = {72.0f, 80.0f, 90.0f, 120.0f};
        const auto plan = resolveQuestAdaptiveRefreshPlan(
            "procedural2b://room03b2/default",
            mobileHighDirect4,
            QuestFoveationMode::Off,
            false,
            false,
            QuestEyeResolution::RoomDefault,
            1.0f,
            1.0f,
            with120);
        CHECK(plan.targetRefreshHz == 120.0f);
        CHECK(plan.effectiveRefreshHz == 120.0f);
        CHECK(!plan.refreshFallbackApplied);
        CHECK(plan.foveationMode == QuestFoveationMode::Dynamic);
    }

    // Capture guard: liveCaptureActive keeps foveation Off while preserving 90/120 Hz refresh target.
    {
        const auto heavyCapture = resolveQuestAdaptiveRefreshPlan(
            "procedural2b://room03b/default",
            mobileHighDirect4,
            QuestFoveationMode::Off,
            false,
            true);
        CHECK(heavyCapture.effectiveRefreshHz == 90.0f);
        CHECK(heavyCapture.foveationMode == QuestFoveationMode::Off);
        CHECK(!heavyCapture.foveationEscalated);

        const auto fastCapture = resolveQuestAdaptiveRefreshPlan(
            kDojoRoom01sAssetPath,
            mobileHighDirect2,
            QuestFoveationMode::Off,
            false,
            true);
        CHECK(fastCapture.effectiveRefreshHz == 120.0f);
        CHECK(fastCapture.foveationMode == QuestFoveationMode::Off);
        CHECK(!fastCapture.foveationEscalated);
    }

    // Explicit foveation override honored alongside auto refresh.
    {
        const auto explicitMed = resolveQuestAdaptiveRefreshPlan(
            "procedural2b://room03b/default",
            mobileHighDirect4,
            QuestFoveationMode::Medium,
            true,
            false);
        CHECK(explicitMed.effectiveRefreshHz == 90.0f);
        CHECK(explicitMed.foveationMode == QuestFoveationMode::Medium);
        CHECK(!explicitMed.foveationEscalated);

        const auto explicitOff = resolveQuestAdaptiveRefreshPlan(
            kDojoRoom01sAssetPath,
            mobileHighDirect2,
            QuestFoveationMode::Off,
            true,
            false);
        CHECK(explicitOff.effectiveRefreshHz == 120.0f);
        CHECK(explicitOff.foveationMode == QuestFoveationMode::Off);
        CHECK(!explicitOff.foveationEscalated);
    }

    // Mobile Low does not escalate foveation, still selects adaptive refresh tier.
    {
        const auto lowPlan = resolveQuestAdaptiveRefreshPlan(
            "procedural2b://room03b/default",
            mobileLow,
            QuestFoveationMode::Off,
            false,
            false);
        CHECK(lowPlan.effectiveRefreshHz == 90.0f);
        CHECK(lowPlan.foveationMode == QuestFoveationMode::Off);
        CHECK(!lowPlan.foveationEscalated);
    }

    // MGFX_XR_CAPTURE=1 env detection.
    {
        unsetenv("MGFX_XR_CAPTURE");
        CHECK(!questLiveCaptureActive(0));
        CHECK(questLiveCaptureActive(5));
        setenv("MGFX_XR_CAPTURE", "1", 1);
        CHECK(questLiveCaptureActive(0));
        unsetenv("MGFX_XR_CAPTURE");
    }
}

void testAppOptionsParsing() {
    {
        const auto def = parseArgs({});
        CHECK(def.questDisplayRefreshHz == 0.0f);
        CHECK(!def.xrRefreshAuto);
        CHECK(def.questFoveation == mdojo::QuestFoveationMode::Off);
        CHECK(!def.questFoveationExplicit);
    }
    {
        const auto autoOpts = parseArgs({"--xr-refresh-hz=auto"});
        CHECK(autoOpts.questDisplayRefreshHz == 0.0f);
        CHECK(autoOpts.xrRefreshAuto);
        CHECK(autoOpts.questFoveation == mdojo::QuestFoveationMode::Off);
        CHECK(!autoOpts.questFoveationExplicit);
    }
    {
        const auto autoExplicitMed = parseArgs({"--xr-refresh-hz=auto", "--xr-foveation=medium"});
        CHECK(autoExplicitMed.xrRefreshAuto);
        CHECK(autoExplicitMed.questFoveation == mdojo::QuestFoveationMode::Medium);
        CHECK(autoExplicitMed.questFoveationExplicit);
    }
    {
        const auto autoExplicitOff = parseArgs({"--xr-refresh-hz=auto", "--xr-foveation=off"});
        CHECK(autoExplicitOff.xrRefreshAuto);
        CHECK(autoExplicitOff.questFoveation == mdojo::QuestFoveationMode::Off);
        CHECK(autoExplicitOff.questFoveationExplicit);
    }
    {
        const auto fixedOverride = parseArgs({"--xr-refresh-hz=auto", "--xr-refresh-hz=120"});
        CHECK(!fixedOverride.xrRefreshAuto);
        CHECK(fixedOverride.questDisplayRefreshHz == 120.0f);
    }
    {
        const auto fixedRoom = parseArgs({"--room=procedural2a://room03m/panel-study-v1", "--xr-refresh-hz=auto"});
        CHECK(fixedRoom.xrRefreshAuto);
        CHECK(!fixedRoom.questFoveationExplicit);
    }
    {
        bool threw = false;
        try {
            (void)parseArgs({"--xr-refresh-hz=75"});
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
    }
}

void testQuestLaunchIntentDecoder() {
    {
        FakeExtraMap map;
        map.setString(mdojo::kQuestXrRefreshHzIntentExtra, "auto");
        const mdojo::QuestLaunchPreferences prefs = mdojo::decodeQuestLaunchPreferences(map);
        CHECK(prefs.xrRefreshAuto);
        CHECK(prefs.xrRefreshHz == 0.0f);
        CHECK(!prefs.invalidXrRefreshHz);
        CHECK(prefs.xrFoveation == mdojo::QuestFoveationMode::Off);
        CHECK(!prefs.xrFoveationExplicit);
    }
    {
        FakeExtraMap map;
        map.setString(mdojo::kQuestXrRefreshHzIntentExtra, "auto");
        map.setString(mdojo::kQuestXrFoveationIntentExtra, "off");
        const mdojo::QuestLaunchPreferences prefs = mdojo::decodeQuestLaunchPreferences(map);
        CHECK(prefs.xrRefreshAuto);
        CHECK(prefs.xrFoveation == mdojo::QuestFoveationMode::Off);
        CHECK(prefs.xrFoveationExplicit);
    }
    {
        FakeExtraMap map;
        map.setString(mdojo::kQuestXrRefreshHzIntentExtra, "90");
        map.setString(mdojo::kQuestXrFoveationIntentExtra, "dynamic");
        const mdojo::QuestLaunchPreferences prefs = mdojo::decodeQuestLaunchPreferences(map);
        CHECK(!prefs.xrRefreshAuto);
        CHECK(prefs.xrRefreshHz == 90.0f);
        CHECK(prefs.xrFoveation == mdojo::QuestFoveationMode::Dynamic);
        CHECK(prefs.xrFoveationExplicit);
    }
    {
        FakeExtraMap map;
        map.setString(mdojo::kQuestXrRefreshHzIntentExtra, "bogus");
        const mdojo::QuestLaunchPreferences prefs = mdojo::decodeQuestLaunchPreferences(map);
        CHECK(prefs.invalidXrRefreshHz);
        CHECK(!prefs.xrRefreshAuto);
    }
}

void testEffectiveRequestedRefreshAndQualification() {
    CHECK(mdojo::resolveQuestEffectiveRequestedRefreshHz(0.0f, "room01s") == 0.0f);
    CHECK(mdojo::resolveQuestEffectiveRequestedRefreshHz(0.0f, "room03s2") == 90.0f);
    CHECK(mdojo::resolveQuestEffectiveRequestedRefreshHz(
              0.0f, "procedural2a://room03s2/zen-enclosed-v1") == 90.0f);
    CHECK(mdojo::resolveQuestEffectiveRequestedRefreshHz(72.0f, "room03s2") == 72.0f);
    CHECK(mdojo::resolveQuestEffectiveRequestedRefreshHz(90.0f, "room01s") == 90.0f);

    mgfx::vk::XRDisplayRefreshFacts facts{};
    facts.requestedHz = 90.0f;
    facts.effectiveHz = 90.0f;
    facts.extensionEnabled = true;
    facts.requestAccepted = true;
    facts.nativeResult = 0;
    facts.requestStatus = mgfx::vk::XRDisplayRefreshRequestStatus::Accepted;
    CHECK(mdojo::xrDisplayRefreshQualified(facts, 90.0f));
    CHECK(mdojo::xrDisplayRefresh90Qualified(facts));
    CHECK(!mdojo::xrDisplayRefreshQualified(facts, 72.0f));

    facts.requestedHz = 72.0f;
    facts.effectiveHz = 72.0f;
    CHECK(mdojo::xrDisplayRefreshQualified(facts, 72.0f));
    CHECK(!mdojo::xrDisplayRefresh90Qualified(facts));

    facts.requestAccepted = false;
    CHECK(!mdojo::xrDisplayRefreshQualified(facts, 72.0f));
}

}  // namespace

int main() {
    testRoomTierClassification();
    testAdaptiveRefreshAndFoveationResolution();
    testAppOptionsParsing();
    testQuestLaunchIntentDecoder();
    testEffectiveRequestedRefreshAndQualification();
    return 0;
}
