#include "app/QuestLaunchIntentDecoder.h"

#include <cstdio>
#include <string>
#include <string_view>
#include <unordered_map>

namespace {

struct FakeExtra {
    bool present = false;
    bool isString = false;
    std::string value;
    bool transportFailed = false;
};

struct FakeExtraMap {
    std::unordered_map<std::string, FakeExtra> entries;
    bool globalTransportFailure = false;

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
        if (globalTransportFailure) {
            status.transportFailed = true;
            return status;
        }
        const auto it = entries.find(extraName);
        if (it == entries.end()) {
            cb(false, false, std::string_view{});
            return status;
        }
        const FakeExtra& entry = it->second;
        if (entry.transportFailed) {
            status.transportFailed = true;
            return status;
        }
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

}  // namespace

int main() {
    using namespace mdojo;
    int failures = 0;
    const auto expect = [&](bool ok, const char* message) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", message);
            ++failures;
        }
    };

    // 1. Empty intent -> safe defaults without invalid flags.
    {
        FakeExtraMap map;
        const auto prefs = decodeQuestLaunchPreferences(map);
        expect(prefs.room == QuestRoom::Room01 && !prefs.invalidRoom, "default room should be Room01");
        expect(prefs.research == QuestResearchLaunch::Deflection, "default research should be Deflection");
        expect(prefs.detail == GraphicsDetail::High && !prefs.invalidDetail, "default detail should be High");
        expect(prefs.eyeResolution == QuestEyeResolution::RoomDefault && !prefs.invalidEyeResolution,
               "default eye resolution should be RoomDefault");
        expect(prefs.eyeScale == 1.0f && !prefs.invalidEyeScale, "default eye scale should be 1.0");
        expect(prefs.sceneScale == 1.0f && !prefs.invalidSceneScale, "default scene scale should be 1.0");
        expect(prefs.profileWindows == 1 && !prefs.invalidRoom03xProfileWindows, "default profileWindows == 1");
        expect(!prefs.invalidRoom03mRecipe && !prefs.invalidRoom05cRecipe, "default recipe flags clear");
        expect(prefs.runSeconds == 0 && !prefs.invalidRunSeconds, "default runSeconds == 0");
        expect(prefs.captureAfterSeconds == 0 && !prefs.invalidCaptureAfterSeconds,
               "default captureAfterSeconds == 0");
    }

    // 2. Room03m explicit null/non-string fixed-extra rejection vs missing ok.
    {
        FakeExtraMap map;
        map.setString(kQuestRoomIntentExtra, "room03m");
        map.setNonStringPresent(kQuestGraphicsDetailIntentExtra);
        map.setNonStringPresent(kQuestEyeResolutionIntentExtra);
        map.setNonStringPresent(kQuestGlowModeIntentExtra);
        const auto prefs = decodeQuestLaunchPreferences(map);
        expect(prefs.room == QuestRoom::Room03m && !prefs.invalidRoom, "room03m token decoded");
        expect(prefs.invalidDetail, "Room03m non-string graphicsDetail must set invalidDetail");
        expect(prefs.invalidEyeResolution, "Room03m non-string eyeResolution must set invalidEyeResolution");
        expect(prefs.invalidGlowMode && prefs.glowModeExplicit,
               "Room03m non-string glowMode must mark explicit and invalid");
        expect(!prefs.invalidTheme && !prefs.invalidRoom03mRecipe,
               "absent Room03m extras remain valid");
    }

    // 3. Room04b3, Room03b2, Room05b URI, Room05c flow & URI routing.
    {
        FakeExtraMap map;
        map.setString(kQuestRoomIntentExtra, "procedural2B://room04b3?preset=cyan-grid");
        const auto prefs = decodeQuestLaunchPreferences(map);
        expect(prefs.room == QuestRoom::Room04b3 && !prefs.invalidRoom, "Room04b3 URI selects Room04b3");
        expect(std::string_view(prefs.room03bRecipe.data()) == "procedural2B://room04b3?preset=cyan-grid",
               "Room04b3 recipe string preserved");
    }
    {
        FakeExtraMap map;
        map.setString(kQuestRoomIntentExtra, "procedural2B://room03b2?tier=low");
        const auto prefs = decodeQuestLaunchPreferences(map);
        expect(prefs.room == QuestRoom::Room03b2 && !prefs.invalidRoom, "Room03b2 URI selects Room03b2");
        expect(std::string_view(prefs.room03bRecipe.data()) == "procedural2B://room03b2?tier=low",
               "Room03b2 recipe string preserved");
    }
    {
        FakeExtraMap map;
        map.setString(kQuestRoomIntentExtra, "procedural2B://room05b?tier=med&seed=17");
        const auto prefs = decodeQuestLaunchPreferences(map);
        expect(prefs.room05bFlow && !prefs.invalidRoom && !prefs.room05bRecipe.empty(),
               "Room05b URI enables room05bFlow");
    }
    {
        FakeExtraMap map;
        map.setString(kQuestRoomIntentExtra, "room05c-flow");
        const auto prefs = decodeQuestLaunchPreferences(map);
        expect(prefs.room05cFlow && !prefs.invalidRoom && !prefs.invalidRoom05cRecipe,
               "room05c-flow routes cleanly without explicit recipe");
    }
    {
        FakeExtraMap map;
        map.setString(kQuestRoomIntentExtra, "procedural2B://room05c?seed=23&density=0.5");
        const auto prefs = decodeQuestLaunchPreferences(map);
        expect(prefs.room05cFlow && !prefs.invalidRoom && !prefs.invalidRoom05cRecipe,
               "Room05c URI routes cleanly");
        expect(std::string_view(prefs.room05cSelector.data()) ==
                   "procedural2B://room05c?seed=23&density=0.5",
               "Room05c selector stores URI");
    }

    // 4. Fixed URI length exceptions vs >16B rejection.
    {
        FakeExtraMap map;
        map.setString(kQuestRoomIntentExtra, std::string(kRoom04x1Uri));
        expect(decodeQuestLaunchPreferences(map).room == QuestRoom::Room04x1, "kRoom04x1Uri admitted");

        map.setString(kQuestRoomIntentExtra, std::string(kRoom03s2Uri));
        expect(decodeQuestLaunchPreferences(map).room == QuestRoom::Room03s2, "kRoom03s2Uri admitted");

        map.setString(kQuestRoomIntentExtra, std::string(kRoom04a1Uri));
        expect(decodeQuestLaunchPreferences(map).room == QuestRoom::Room04a1, "kRoom04a1Uri admitted");

        map.setString(kQuestRoomIntentExtra, "room-token-over-16-bytes");
        const auto rejected = decodeQuestLaunchPreferences(map);
        expect(rejected.invalidRoom && rejected.room == QuestRoom::Room01,
               "unknown >16B room token must fail closed to invalidRoom");
    }

    // 5. runSeconds (7|30|60 + non-string rejection) and captureAfterSeconds (5 + non-string rejection).
    {
        for (const auto& [text, expected] :
             {std::pair{"7", 7u}, std::pair{"30", 30u}, std::pair{"60", 60u}}) {
            FakeExtraMap map;
            map.setString(kQuestRunSecondsIntentExtra, text);
            const auto prefs = decodeQuestLaunchPreferences(map);
            expect(prefs.runSeconds == expected && !prefs.invalidRunSeconds,
                   "runSeconds 7/30/60 must parse");
        }
        FakeExtraMap bad;
        bad.setNonStringPresent(kQuestRunSecondsIntentExtra);
        expect(decodeQuestLaunchPreferences(bad).invalidRunSeconds,
               "non-string runSeconds must fail closed");

        FakeExtraMap capOk;
        capOk.setString(kQuestCaptureAfterSecondsIntentExtra, "5");
        const auto capOkPrefs = decodeQuestLaunchPreferences(capOk);
        expect(capOkPrefs.captureAfterSeconds == 5 && !capOkPrefs.invalidCaptureAfterSeconds,
               "captureAfterSeconds 5 must parse");

        capOk.setString(kQuestCaptureAfterSecondsIntentExtra, "10");
        const auto capTenPrefs = decodeQuestLaunchPreferences(capOk);
        expect(capTenPrefs.captureAfterSeconds == 10 && !capTenPrefs.invalidCaptureAfterSeconds,
               "captureAfterSeconds 10 must parse");
        capOk.setString(kQuestCaptureAfterSecondsIntentExtra, "9");
        expect(decodeQuestLaunchPreferences(capOk).invalidCaptureAfterSeconds,
               "unsupported capture timing must fail closed");

        FakeExtraMap capBad;
        capBad.setNonStringPresent(kQuestCaptureAfterSecondsIntentExtra);
        expect(decodeQuestLaunchPreferences(capBad).invalidCaptureAfterSeconds,
               "non-string captureAfterSeconds must set invalidCaptureAfterSeconds");
    }

    // 6. profileWindows (40 admitted on general automatedTest/Room04x1, rejected on Room03x).
    {
        FakeExtraMap okMap;
        okMap.setString(kQuestAutomatedTestIntentExtra, "basic");
        okMap.setString(kQuestProfileWindowsIntentExtra, "40");
        const auto okPrefs = decodeQuestLaunchPreferences(okMap);
        expect(okPrefs.profileWindows == 40 && !okPrefs.invalidRoom03xProfileWindows,
               "profileWindows 40 accepted on non-fixed room");

        FakeExtraMap r03xMap;
        r03xMap.setString(kQuestRoomIntentExtra, "room03x");
        r03xMap.setString(kQuestAutomatedTestIntentExtra, "basic");
        r03xMap.setString(kQuestProfileWindowsIntentExtra, "40");
        const auto r03xPrefs = decodeQuestLaunchPreferences(r03xMap);
        expect(r03xPrefs.room == QuestRoom::Room03x && r03xPrefs.invalidRoom03xProfileWindows,
               "Room03x must reject profileWindows 40");
    }

    // 7. 32-hex runToken on automatedTest / liveFrameTrace (lowercase hex only).
    {
        FakeExtraMap okMap;
        okMap.setString(kQuestAutomatedTestIntentExtra, "basic");
        okMap.setString(kQuestRunTokenIntentExtra, "0123456789abcdef0123456789abcdef");
        const auto okPrefs = decodeQuestLaunchPreferences(okMap);
        expect(okPrefs.automatedTest && !okPrefs.invalidAutomationRunToken &&
                   std::string_view(okPrefs.automationRunToken.data()) ==
                       "0123456789abcdef0123456789abcdef",
               "32-lowercase-hex runToken should validate cleanly");

        FakeExtraMap missingTokenMap;
        missingTokenMap.setString(kQuestLiveFrameTraceIntentExtra, "on");
        const auto missingTokenPrefs = decodeQuestLaunchPreferences(missingTokenMap);
        expect(missingTokenPrefs.liveFrameTrace && missingTokenPrefs.invalidAutomationRunToken,
               "missing runToken with liveFrameTrace on must mark invalidAutomationRunToken");

        FakeExtraMap upperHexMap;
        upperHexMap.setString(kQuestAutomatedTestIntentExtra, "basic");
        upperHexMap.setString(kQuestRunTokenIntentExtra, "0123456789abcdef0123456789ABCDEF");
        expect(decodeQuestLaunchPreferences(upperHexMap).invalidAutomationRunToken,
               "uppercase hex runToken must set invalidAutomationRunToken");

        FakeExtraMap badHexMap;
        badHexMap.setString(kQuestAutomatedTestIntentExtra, "basic");
        badHexMap.setString(kQuestRunTokenIntentExtra, "0123456789abcdef0123456789zzzzzz");
        expect(decodeQuestLaunchPreferences(badHexMap).invalidAutomationRunToken,
               "non-hex 32-char runToken must set invalidAutomationRunToken");
    }

    // 8. transportFailed fails closed immediately.
    {
        FakeExtraMap failMap;
        failMap.setString(kQuestAutomatedTestIntentExtra, "basic");
        FakeExtra failedExtra{};
        failedExtra.transportFailed = true;
        failMap.entries[kQuestGfxProfileIntentExtra] = failedExtra;
        const auto prefs = decodeQuestLaunchPreferences(failMap);
        expect(prefs.research == QuestResearchLaunch::Invalid && prefs.invalidProfile &&
                   prefs.invalidRoom,
               "transport failure returns failedQuestLaunchPreferences");
    }

    // 9. xrFoveation (off|none|low|medium|high|dynamic) and xrRefreshHz (0|72|80|90|120).
    {
        FakeExtraMap map;
        map.setString(kQuestXrFoveationIntentExtra, "medium");
        map.setString(kQuestXrRefreshHzIntentExtra, "80");
        const auto prefs = decodeQuestLaunchPreferences(map);
        expect(!prefs.invalidXrFoveation && prefs.xrFoveation == QuestFoveationMode::Medium,
               "xrFoveation medium decoded cleanly");
        expect(!prefs.invalidXrRefreshHz && prefs.xrRefreshHz == 80.0f,
               "xrRefreshHz 80 decoded cleanly");

        FakeExtraMap dynMap;
        dynMap.setString(kQuestXrFoveationIntentExtra, "dynamic");
        dynMap.setString(kQuestXrRefreshHzIntentExtra, "90");
        const auto dynPrefs = decodeQuestLaunchPreferences(dynMap);
        expect(!dynPrefs.invalidXrFoveation && dynPrefs.xrFoveation == QuestFoveationMode::Dynamic,
               "xrFoveation dynamic decoded cleanly");
        expect(!dynPrefs.invalidXrRefreshHz && dynPrefs.xrRefreshHz == 90.0f,
               "xrRefreshHz 90 decoded cleanly");

        FakeExtraMap badMap;
        badMap.setString(kQuestXrFoveationIntentExtra, "extreme");
        badMap.setString(kQuestXrRefreshHzIntentExtra, "60");
        const auto badPrefs = decodeQuestLaunchPreferences(badMap);
        expect(badPrefs.invalidXrFoveation, "unknown xrFoveation must set invalidXrFoveation");
        expect(badPrefs.invalidXrRefreshHz, "unsupported xrRefreshHz must set invalidXrRefreshHz");
    }

    if (failures != 0) return 1;
    std::printf("quest launch intent decoder contract OK\n");
    return 0;
}
