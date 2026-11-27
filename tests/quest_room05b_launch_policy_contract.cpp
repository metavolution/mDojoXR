#include "app/QuestRoom05bLaunchPolicy.h"
#include "app/QuestRoom05cLaunchPolicy.h"

#include <cstdio>
#include <string>
#include <string_view>

int main() {
    using namespace mdojo;
    int failures = 0;
    const auto expect = [&](bool ok, const char* message) {
        if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); ++failures; }
    };
    for (std::string_view legacy : {"", "room05b", "room05b-flow", "room05c-flow", "room01"}) {
        const auto result = resolveQuestRoom05bLaunch(legacy, false);
        expect(result.valid && !result.selected && result.canonicalUri.empty(),
               "unrelated or legacy token selected bridge");
    }
    std::string temporary = "procedural2B://room05b?tier=med&seed=91&density=0.5";
    const auto selected = resolveQuestRoom05bLaunch(temporary, false);
    expect(selected.valid && selected.selected &&
           selected.canonicalUri == "procedural2B://room05b?version=1&seed=91&density=0.5&tier=med",
           "bridge URI did not canonicalize");
    temporary.assign(temporary.size(), 'x');
    expect(selected.canonicalUri == "procedural2B://room05b?version=1&seed=91&density=0.5&tier=med",
           "canonical selection borrowed caller storage");
    expect(!resolveQuestRoom05bLaunch(selected.canonicalUri, true).valid &&
           !resolveQuestRoom05cLaunch({}, true, true, room05c::kCanonicalUri).valid,
           "Room05c recipe extra must reject for the bridge");
    for (std::string_view invalid : {"procedural2B://room05bx", "procedural2B://room05b?",
            "procedural2B://room05b?seed=1&seed=2", "procedural2B://room05b?density=nan",
            "procedural2B://room05b?version=2", "procedural2B://room05b?tier=ultra"}) {
        expect(!resolveQuestRoom05bLaunch(invalid, false).valid, "invalid bridge URI accepted");
    }
    const std::string oversized = "procedural2B://room05b?seed=" +
        std::string(room03b::kMaxRecipeLength, '1');
    expect(!resolveQuestRoom05bLaunch(oversized, false).valid, "oversized URI accepted");
    const auto defaults = resolveQuestRoom05bLaunch("procedural2B://room05b", false);
    expect(defaults.valid && defaults.selected &&
           defaults.canonicalUri == room05b::canonicalUri(room05b::Recipe{}),
           "omitted tier or seed did not use the grammar defaults");
    return failures == 0 ? 0 : 1;
}
