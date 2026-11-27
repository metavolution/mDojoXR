#include "mgfx/TemporalRigidHistory.h"
#include "mgfx/TemporalHistoryAdmission.h"

int main() {
    using namespace mgfx;
    TemporalRigidHistory history(2);
    const TemporalRigidPose first{{42, 7}, math::mat4(1.0f)};
    if (!history.commit(std::span(&first, 1), 11)) return 1;
    math::mat4 previous{};
    if (!history.findPredecessor({42, 7}, 11, previous)) return 2;
    if (history.findPredecessor({42, 8}, 11, previous)) return 3;
    if (history.findPredecessor({43, 7}, 11, previous)) return 4;
    if (history.findPredecessor({42, 7}, 10, previous)) return 5;
    // A rejected submission performs no commit and retains the predecessor.
    const TemporalRigidPose candidate{{42, 8}, math::mat4(1.0f)};
    if (!history.findPredecessor({42, 7}, 11, previous)) return 6;
    if (!history.commit(std::span(&candidate, 1), 12)) return 7;
    if (history.findPredecessor({42, 7}, 12, previous)) return 8;
    if (!history.findPredecessor({42, 8}, 12, previous)) return 9;
    TemporalWindPilotFacts facts{true, true, true, true, true, true, true, true};
    if (!admitsTemporalWindPilot(facts)) return 10;
    facts.oneChunk = false;
    if (admitsTemporalWindPilot(facts)) return 11;
    facts.oneChunk = true; facts.stableRevision = false;
    if (admitsTemporalWindPilot(facts)) return 12;
    facts.stableRevision = true; facts.firstWindDraw = false;
    if (admitsTemporalWindPilot(facts)) return 13;
    facts.firstWindDraw = true; facts.permittedFlags = false;
    if (admitsTemporalWindPilot(facts)) return 14;
    if (!validTemporalViewPredecessor(true, 11, 3, 4, 12, 3, 4, true, 1, 1)) return 15;
    if (validTemporalViewPredecessor(true, 11, 3, 4, 12, 3, 5, true, 1, 1)) return 16;
    if (validTemporalViewPredecessor(true, 11, 3, 4, 12, 5, 4, true, 1, 1)) return 17;
    if (validTemporalViewPredecessor(true, 11, 3, 4, 13, 3, 4, true, 1, 1)) return 18;
    if (validTemporalViewPredecessor(true, 11, 3, 0, 12, 3, 0, true, 1, 1)) return 19;
    if (!validTemporalViewPredecessor(true, 11, 3, 0, 12, 3, 0, false, 1, 1)) return 20;
    // Successful shader publication invalidates the old view; rejected reload
    // keeps its generation, and only accepted frames settle a new predecessor.
    if (validTemporalViewPredecessor(true, 11, 3, 4, 12, 3, 4, true, 1, 2)) return 21;
    if (!validTemporalViewPredecessor(true, 11, 3, 4, 12, 3, 4, true, 1, 1)) return 22;
    if (!validTemporalViewPredecessor(true, 12, 3, 4, 13, 3, 4, true, 2, 2)) return 23;
    if (validTemporalViewPredecessor(true, 11, 3, 4, 12, 3, 4, true, 0, 0)) return 24;
    TemporalHistoryAdmission implicit;
    implicit.reject(TemporalHistoryRejection::UnprovenImplicitMotion);
    if (implicit.allowsReprojection() || !implicit.rejectedBy(TemporalHistoryRejection::UnprovenImplicitMotion)) return 25;
    if (implicit.rejectedBy(TemporalHistoryRejection::UnprovenRigidTransform)) return 26;
    implicit.reject(TemporalHistoryRejection::InstancedMotion);
    if (!implicit.rejectedBy(TemporalHistoryRejection::InstancedMotion) || implicit.allowsReprojection()) return 27;
}
