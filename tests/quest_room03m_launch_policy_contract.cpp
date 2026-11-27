#include "app/QuestRoom03mLaunchPolicy.h"
#include "app/Room03mSelection.h"

#include <cstdio>
#include <limits>
#include <string>

int main() {
    using namespace mdojo;
    int checks = 0;
    int failures = 0;
    const auto expect = [&](bool value, const char* message) {
        ++checks;
        if (!value) {
            ++failures;
            std::fprintf(stderr, "FAIL: %s\n", message);
        }
    };
    const auto rejects = [&](auto change, const char* message) {
        QuestRoom03mLaunchIntent intent;
        change(intent);
        expect(!admitsQuestRoom03mLaunch(intent), message);
    };

    for (const bool isRoom03m : {false, true}) {
        const auto absent = resolveQuestRoom03mRecipe(isRoom03m, false, false, {});
        expect(absent.valid && absent.canonicalUri == kRoom03mUri,
               "omitted recipe did not retain default");
    }
    const auto checkUri = [&](std::string_view uri) {
        std::string borrowed(uri);
        const auto selectedRecipe = resolveQuestRoom03mRecipe(true, true, true, borrowed);
        expect(selectedRecipe.valid && selectedRecipe.canonicalUri == uri,
               "canonical recipe was rejected");
        borrowed.assign(borrowed.size(), 'x');
        expect(selectedRecipe.canonicalUri == uri, "recipe borrowed temporary input");
        for (const bool automated : {false, true}) {
            QuestRoom03mLaunchIntent intent;
            intent.automatedTest = automated;
            AppOptions options;
            if (selectedRecipe.valid)
                applyRoom03mSelection(options, selectedRecipe.canonicalUri);
            expect(admitsQuestRoom03mLaunch(intent) && options.roomAsset == uri &&
                   options.graphicsProfile == "mobile" && options.graphicsDetail == "high" &&
                   options.questEyeResolution == QuestEyeResolution::Quest3Panel &&
                   options.room01sRenderRecipe == Room01sRenderRecipe::Direct4,
                   "recipe identity or fixed policy changed during selection");
        }
        expect(!resolveQuestRoom03mRecipe(false, true, true, uri).valid,
               "recipe accepted for another room");
    };
    for (auto uri : kRoom03mUris) checkUri(uri);
    for (auto uri : kRoom03mStreamUris) checkUri(uri);
    for (auto uri : kRoom03mCounterflowUris) checkUri(uri);
    checkUri(kRoom03mPanelStudyUri);
    checkUri(kRoom03mPanelStudyReadableUri);
    for (auto invalid : {std::string_view{}, std::string_view{"room03m"},
                         std::string_view{"procedural2a://room03m/panel-study-v3"},
                         std::string_view{"procedural2a://room03m/panel-study-v2?"},
                         std::string_view{"procedural2a://room03m/panel-study-v2?width=2"},
                         std::string_view{"procedural2a://room03m/panel-study-v1?extra=1"},
                         std::string_view{"procedural2a://room03m/digital-dojo-v2?cadence=5"}}) {
        expect(!resolveQuestRoom03mRecipe(true, true, true, invalid).valid,
               "invalid or noncanonical recipe accepted");
    }
    expect(!resolveQuestRoom03mRecipe(true, true, false, {}).valid,
           "null or non-string recipe accepted");

    static_assert(admitsQuestRoom03mLaunch(QuestRoom03mLaunchIntent{}));
    QuestRoom03mLaunchIntent matching;
    matching.eyeResolution = QuestEyeResolution::Quest3Panel;
    matching.recipe = Room01sRenderRecipe::Direct4;
    matching.glowMode = GlowMode::ModeledHalo;
    matching.glowModeExplicit = true;
    expect(admitsQuestRoom03mLaunch(matching), "explicit matching intent rejected");
    for (const auto resolution : {QuestEyeResolution::RoomDefault, QuestEyeResolution::Quest3Panel}) {
        for (const auto recipe : {Room01sRenderRecipe::Auto, Room01sRenderRecipe::Direct4}) {
            auto intent = matching;
            intent.eyeResolution = resolution;
            intent.recipe = recipe;
            expect(admitsQuestRoom03mLaunch(intent), "default/explicit allowed choices rejected");
        }
    }

    // Selection remains the existing canonical producer and fixes the native envelope.
    AppOptions selected;
    applyRoom03mSelection(selected, kRoom03mUri);
    expect(selected.roomAsset == kRoom03mUri && selected.graphicsProfile == "mobile" &&
           selected.graphicsDetail == "high" &&
           selected.questEyeResolution == QuestEyeResolution::Quest3Panel &&
           selected.questEyeRenderScale == 1.0f && selected.sceneRenderScale == 1.0f &&
           selected.room01sRenderRecipe == Room01sRenderRecipe::Direct4 &&
           selected.questFoveation == QuestFoveationMode::Off &&
           lookupRoom03mSelection(selected.roomAsset)->cycleMultiplier == 1,
           "default Room03m selection or native envelope changed");

    rejects([](auto& v) { v.detail = GraphicsDetail::Low; }, "low detail accepted");
    rejects([](auto& v) { v.theme = SceneTheme::Winter; }, "theme accepted");
    rejects([](auto& v) { v.eyeResolution = QuestEyeResolution::RuntimeRecommended; },
            "recommended extent accepted");
    rejects([](auto& v) { v.eyeScale = 0.5f; }, "scaled eye accepted");
    rejects([](auto& v) { v.sceneScale = 0.5f; }, "scaled scene accepted");
    for (const auto value : {std::numeric_limits<float>::quiet_NaN(),
                             std::numeric_limits<float>::infinity(),
                             -std::numeric_limits<float>::infinity()}) {
        auto eye = matching;
        eye.eyeScale = value;
        expect(!admitsQuestRoom03mLaunch(eye), "nonfinite eye scale accepted");
        auto scene = matching;
        scene.sceneScale = value;
        expect(!admitsQuestRoom03mLaunch(scene), "nonfinite scene scale accepted");
    }
    rejects([](auto& v) { v.recipe = Room01sRenderRecipe::Direct2; }, "Direct2 accepted");
    rejects([](auto& v) { v.recipe = Room01sRenderRecipe::CompositeFxaa; }, "composite accepted");
    rejects([](auto& v) { v.content = Room01sContent::Lean; }, "lean content accepted");
    rejects([](auto& v) { v.geometry = Room01sGeometry::ShellV1; }, "shell geometry accepted");
    rejects([](auto& v) { v.directDitherEnabled = false; }, "disabled dithering accepted");
    rejects([](auto& v) { v.foveation = QuestFoveationMode::Low; }, "foveation accepted");
    rejects([](auto& v) { v.foveation = QuestFoveationMode::None; }, "non-off foveation accepted");
    rejects([](auto& v) { v.glowModeExplicit = true; v.glowMode = GlowMode::ScreenSpaceBloom; },
            "explicit bloom accepted");
    rejects([](auto& v) { v.invalidExtra = true; }, "malformed fixed-policy extra accepted");

    for (const unsigned windows : {1u, 2u, 5u}) {
        auto automated = matching;
        automated.automatedTest = true;
        automated.profileWindows = windows;
        expect(admitsQuestRoom03mLaunch(automated), "supported automated window count rejected");
    }
    for (const unsigned windows : {0u, 3u, 40u}) {
        auto automated = matching;
        automated.automatedTest = true;
        automated.profileWindows = windows;
        expect(!admitsQuestRoom03mLaunch(automated), "unsupported automated window count accepted");
    }
    rejects([](auto& v) { v.automatedTest = true; v.invalidProfileWindows = true; },
            "malformed automated window extra accepted");
    auto live = matching;
    live.profileWindows = 40;
    live.invalidProfileWindows = true;
    expect(admitsQuestRoom03mLaunch(live), "unused live profile-window value changed admission");

    std::printf("quest_room03m_launch_policy_contract: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
