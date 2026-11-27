#include <array>
#include <cstdio>
#include <vector>

#include "session/SessionReadView.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool checkCueTraversalPreservesProducerOrder() {
    const std::array<mdojo::PresentationCue, 2> modeCues = {{
        {mdojo::CueId::WellnessStationReached, {1.0f, 0.0f, 0.0f}},
        {mdojo::CueId::PracticeTargetHit,      {2.0f, 0.0f, 0.0f}},
    }};
    const std::array<mdojo::PresentationCue, 2> arenaCues = {{
        {mdojo::CueId::MarksmanCharge, {3.0f, 0.0f, 0.0f}},
        {mdojo::CueId::BoltFire,        {4.0f, 0.0f, 0.0f}},
    }};

    mdojo::SessionReadView view;
    view.presentationCues = modeCues;
    view.combat.available = true;
    view.combat.cues = arenaCues;

    std::vector<mdojo::CueId> observed;
    view.forEachPresentationCue([&](const mdojo::PresentationCue& cue) {
        observed.push_back(cue.id);
    });

    const std::array<mdojo::CueId, 4> expected = {{
        mdojo::CueId::WellnessStationReached,
        mdojo::CueId::PracticeTargetHit,
        mdojo::CueId::MarksmanCharge,
        mdojo::CueId::BoltFire,
    }};
    if (observed.size() != expected.size()) {
        return fail("cue traversal changed the number of borrowed cues");
    }
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (observed[i] != expected[i]) {
            return fail("cue traversal did not preserve mode-before-arena order");
        }
    }
    return true;
}

bool checkCueTraversalAcceptsAbsentProducers() {
    mdojo::SessionReadView view;
    std::size_t observed = 0;
    view.forEachPresentationCue([&](const mdojo::PresentationCue&) {
        ++observed;
    });
    return observed == 0 || fail("empty cue spans produced a presentation cue");
}

}  // namespace

int main() {
    const bool ok = checkCueTraversalPreservesProducerOrder() &&
                    checkCueTraversalAcceptsAbsentProducers();
    if (!ok) return 1;
    std::printf("session read view contract ok\n");
    return 0;
}
