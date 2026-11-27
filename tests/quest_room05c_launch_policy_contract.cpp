#include "app/QuestRoom05cLaunchPolicy.h"
#include "app/SceneAssetSelection.h"

#include <cstdio>
#include <string>

int main() {
    using namespace mdojo;
    int failures = 0;
    const auto expect = [&](bool condition, const char* message) {
        if (!condition) { std::fprintf(stderr, "FAIL: %s\n", message); ++failures; }
    };
    for (std::string_view other : {"", "room05c", "room01", "procedural2B://room04b3"}) {
        auto absent = resolveQuestRoom05cLaunch(other, false, false, {});
        expect(absent.valid && !absent.selected && absent.canonicalUri.empty(),
               "unrelated selector acquired a Flow default");
        expect(!resolveQuestRoom05cLaunch(other, true, true, room05c::kCanonicalUri).valid,
               "recipe admitted without Flow selector");
    }
    expect(!isRoom05cUri("room05c"), "bare legacy identity changed");
    auto defaults = resolveQuestRoom05cLaunch(kQuestRoom05cFlowSelector, false, false, {});
    expect(defaults.valid && defaults.selected &&
           defaults.canonicalUri == room05c::canonicalUri(room05c::Recipe{}),
           "explicit selector default is incorrect");
    std::string borrowed = "procedural2B://room05c?seed=91&density=0.5&tier=med";
    auto selected = resolveQuestRoom05cLaunch(kQuestRoom05cFlowSelector, true, true, borrowed);
    auto direct = resolveQuestRoom05cLaunch(borrowed, false, false, {});
    expect(selected.valid && selected.selected && direct.valid &&
           selected.canonicalUri == direct.canonicalUri, "URI routes differ");
    const auto expected = selected.canonicalUri;
    borrowed.assign(borrowed.size(), 'x');
    expect(selected.canonicalUri == expected && direct.canonicalUri == expected,
           "selection retained temporary storage");
    AppOptions options;
    options.forestRoom = options.proceduralRoom = true;
    applyRoom05cSelection(options, selected.canonicalUri);
    const auto assets = selectSceneAssets(options);
    const auto* route = findProceduralRoomRoute(assets.roomAssetPath);
    expect(options.roomAsset == expected && assets.roomAssetPath == expected &&
           assets.usesProceduralRoom && route && route->workloadId == "room05c" &&
           !options.forestRoom && !options.proceduralRoom,
           "shared selection or workload identity diverged");
    expect(resolveQuestRoom05cLaunch(expected, true, true, expected).valid,
           "matching direct URI and extra rejected");
    expect(!resolveQuestRoom05cLaunch(expected, true, true, room05c::kCanonicalUri).valid,
           "conflicting direct URI and extra accepted");
    expect(!resolveQuestRoom05cLaunch(kQuestRoom05cFlowSelector, true, false, {}).valid,
           "null/non-string recipe accepted");
    for (std::string_view invalid : {"", "room05c", "procedural2B://room04b3",
            "procedural2B://room05c?seed=1&seed=2", "procedural2B://room05c?density=nan",
            "procedural2B://room05c?version=2", "procedural2B://room05cx"}) {
        expect(!resolveQuestRoom05cLaunch(kQuestRoom05cFlowSelector, true, true, invalid).valid,
               "malformed or wrong-family recipe accepted");
    }
    expect(!resolveQuestRoom05cLaunch("procedural2B://room05cx", false, false, {}).valid,
           "malformed URI selector accepted");
    std::string oversized = "procedural2B://room05c?seed=" + std::string(kQuestRoom05cRecipeMaxBytes, '1');
    expect(!resolveQuestRoom05cLaunch(oversized, false, false, {}).valid &&
           !resolveQuestRoom05cLaunch(kQuestRoom05cFlowSelector, true, true, oversized).valid,
           "oversized recipe accepted");
    return failures == 0 ? 0 : 1;
}
