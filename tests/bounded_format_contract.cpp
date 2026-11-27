#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "persistence/BoundedFormat.h"
#include "persistence/CombatSummaryWriter.h"
#include "persistence/MovementSummaryWriter.h"

// Contract for BoundedFormat + the sidecar writers' truncation guard:
//   - formatInto reports whether the whole string fit (vs snprintf's silent
//     clip), always leaving dst NUL-terminated;
//   - the movement/combat summary documents provably fit their fixed buffers
//     even at maximum field widths (headroom proof), so a real session can
//     never persist a truncated sidecar -- if a future field breaks that, the
//     builder reports ok=false and the writer refuses to write;
//   - happy-path content is unchanged (default single-arg builders still
//     produce the same document existing readers/contracts expect);
//   - the HUD POD labels' longest patterns still fit their char[32] capacity
//     (the exact bug class the 07-11 audit patched one instance of), and a
//     longer label is caught rather than silently clipped.

namespace {

using mdojo::MovementSummary;
using mdojo::SessionSummary;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

bool has(const std::string& hay, const char* needle) {
    return hay.find(needle) != std::string::npos;
}

bool checkFormatIntoReportsFitAndTruncation() {
    char b[8];

    if (!mdojo::formatInto(b, sizeof(b), "%s", "abc")) return fail("normal write should fit");
    if (std::strcmp(b, "abc") != 0) return fail("normal write wrong content");

    // Exact fit: 3 chars + NUL exactly fills cap 4.
    if (!mdojo::formatInto(b, 4, "%s", "abc")) return fail("exact fit should report true");
    if (std::strcmp(b, "abc") != 0) return fail("exact fit wrong content");

    // One past: 4 chars need 5 bytes but cap is 4 -> truncation, NUL-terminated.
    if (mdojo::formatInto(b, 4, "%s", "abcd")) return fail("one-over should report false");
    if (std::strlen(b) != 3) return fail("truncated buffer must be NUL-terminated prefix");

    // Well over.
    if (mdojo::formatInto(b, 4, "%s", "abcdefghij")) return fail("overflow should report false");
    if (std::strlen(b) != 3) return fail("overflowed buffer must stop at cap-1");

    // Empty format.
    if (!mdojo::formatInto(b, sizeof(b), "%s", "")) return fail("empty content should fit");
    if (b[0] != '\0') return fail("empty content should NUL-terminate");

    // No room even for the NUL.
    if (mdojo::formatInto(b, 0, "x")) return fail("cap 0 must report false");

    return true;
}

bool checkMovementSummaryFitsAtMaxWidth() {
    // Real-ish data: happy-path content is what existing readers expect.
    MovementSummary s;
    s.frames = 500;
    s.overheadPrompts = 2;
    s.jerkyPrompts = 3;
    bool ok = false;
    const std::string json = mdojo::movementSummaryJson(s, &ok);
    if (!ok) return fail("a normal movement summary must fit its buffer");
    if (!has(json, "mdojoxr.movementSummary.v3")) return fail("movement json missing schema");
    if (!has(json, "\"jerkyPrompts\": 3")) return fail("movement json missing jerkyPrompts");
    // Default single-arg overload still works (existing call sites unchanged).
    if (mdojo::movementSummaryJson(s) != json) return fail("single-arg builder drifted");

    // Headroom proof: every unsigned field at its widest (10 digits) plus large
    // plausible float magnitudes still fits buf[768]. If the schema ever grows
    // past the bounded writer buffer, this assertion fails instead of a sidecar
    // silently truncating in production.
    MovementSummary wide;
    wide.frames = UINT32_MAX;
    wide.overheadPrompts = UINT32_MAX;
    wide.lowGuardPrompts = UINT32_MAX;
    wide.sidewaysPrompts = UINT32_MAX;
    wide.crossBodyPrompts = UINT32_MAX;
    wide.offHandPrompts = UINT32_MAX;
    wide.reachDeadCellCount = UINT32_MAX;
    wide.jerkyPrompts = UINT32_MAX;
    wide.offHandGuardTrackedSeconds = 999999.999f;
    wide.offHandGuardRaisedSeconds = 999999.999f;
    wide.offHandGuardCoverage01 = 999999.999f;
    wide.durationSeconds = 999999.999;
    wide.promptActiveSeconds = 999999.999f;
    wide.rightHandTravelM = 999999.999f;
    wide.leftHandTravelM = 999999.999f;
    wide.travelAsymmetryIndex = 999999.999f;
    wide.handSymmetryEvidenceSufficient = true;
    wide.reachEnvelopeCoverage01 = 999999.999f;
    wide.reachTrackedSeconds = 999999.999f;
    wide.reachEvidenceSufficient = true;
    wide.crossBodyTrackedSeconds = 999999.999f;
    wide.crossBodyReachSeconds = 999999.999f;
    wide.crossBodyCoverage01 = 999999.999f;
    wide.crossBodyEvidenceSufficient = true;
    wide.flowSmoothness01 = 999999.999f;
    wide.flowSampleSeconds = 999999.999f;
    wide.flowEvidenceSufficient = true;
    wide.stillnessSeconds = 999999.999f;
    wide.peakHandSpeedMps = 999999.999f;
    bool wideOk = false;
    (void)mdojo::movementSummaryJson(wide, &wideOk);
    if (!wideOk) return fail("movement summary must have real headroom at max field widths");
    return true;
}

bool checkCombatSummaryFitsAtMaxWidth() {
    SessionSummary s;
    std::snprintf(s.mode, sizeof(s.mode), "immortal");
    std::snprintf(s.stage, sizeof(s.stage), "SURVIVAL");
    s.score = 42;
    bool ok = false;
    const std::string json = mdojo::combatSummaryJson(s, &ok);
    if (!ok) return fail("a normal combat summary must fit its buffer");
    if (!has(json, "mdojoxr.combatSummary.v9")) return fail("combat json missing schema");
    if (!has(json, "\"holdsCompleted\": 0")) return fail("combat json missing holdsCompleted");
    if (mdojo::combatSummaryJson(s) != json) return fail("single-arg builder drifted");

    // Headroom proof: labels at full POD width (mode[16] -> 15 chars,
    // stage[32] -> 31 chars) and every unsigned field at 10 digits still fits
    // buf[1920].
    SessionSummary wide;
    std::memset(wide.mode, 'X', sizeof(wide.mode) - 1);
    std::memset(wide.stage, 'X', sizeof(wide.stage) - 1);
    wide.frames = UINT32_MAX;
    wide.score = UINT32_MAX;
    wide.deflections = UINT32_MAX;
    wide.dronesDestroyed = UINT32_MAX;
    wide.hitsTaken = UINT32_MAX;
    wide.offHandBlocks = UINT32_MAX;
    wide.bestCombo = UINT32_MAX;
    wide.focusBonusPoints = UINT32_MAX;
    wide.stagesCleared = UINT32_MAX;
    wide.holdsCompleted = UINT32_MAX;
    wide.basicDrill.completedDrills = UINT32_MAX;
    wide.basicDrill.targetActions = UINT32_MAX;
    wide.basicDrill.defenseActions = UINT32_MAX;
    wide.basicDrill.targetCurriculumCredits = UINT32_MAX;
    wide.basicDrill.defenseCurriculumCredits = UINT32_MAX;
    wide.basicDrill.adaptiveBonusCredits = UINT32_MAX;
    wide.basicDrill.spatialSymmetryQualifiedBlocks = UINT32_MAX;
    wide.basicDrill.phaseTargetCredits = UINT32_MAX;
    wide.basicDrill.phaseTargetGoal = UINT32_MAX;
    wide.basicDrill.phaseDefenseCredits = UINT32_MAX;
    wide.basicDrill.phaseDefenseGoal = UINT32_MAX;
    wide.durationSeconds = 999999.999;
    wide.hullRemaining = 999999.9f;
    wide.stageSeconds = 999999.999f;
    bool wideOk = false;
    (void)mdojo::combatSummaryJson(wide, &wideOk);
    if (!wideOk) return fail("combat summary must have real headroom at max field widths");
    return true;
}

bool checkHudLabelCapacity() {
    // HudModel::levelLabel / movementPrompt are char[32] POD (gameplay/
    // GameSystem.h). These are the exact runtime label patterns; the string
    // arguments mirror FlowGuideMode::stationLabel and LevelDirector::
    // levelName -- if a longer station/level label is ever added, this test
    // fails, making the capacity a compile-and-run thought instead of a
    // silent clip (the 07-11 audit's one real bug).
    char label[32];

    // The tightest wellness cue: "REACH OVERHEAD" is the longest station label.
    if (!mdojo::formatInto(label, sizeof(label), "FLOW: BREATHE > %s", "REACH OVERHEAD")) {
        return fail("longest wellness breathe cue must fit levelLabel[32]");
    }
    if (!mdojo::formatInto(label, sizeof(label), "FLOW: %s", "REACH OVERHEAD")) {
        return fail("longest wellness station label must fit levelLabel[32]");
    }
    if (!mdojo::formatInto(label, sizeof(label), "FLOW: HOLD STILL %d%%", 100)) {
        return fail("hold-still cue must fit levelLabel[32]");
    }
    if (!mdojo::formatInto(label, sizeof(label), "%s", "LEVEL 1  MARKSMAN")) {
        return fail("longest immortal level name must fit levelLabel[32]");
    }

    // Guard proves it would catch a genuinely-too-long label rather than clip.
    if (mdojo::formatInto(label, sizeof(label), "FLOW: BREATHE > %s",
                          "REACH OVERHEAD AND HOLD LONGER")) {
        return fail("an over-capacity label must be reported, not silently truncated");
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkFormatIntoReportsFitAndTruncation() && ok;
    ok = checkMovementSummaryFitsAtMaxWidth() && ok;
    ok = checkCombatSummaryFitsAtMaxWidth() && ok;
    ok = checkHudLabelCapacity() && ok;
    if (!ok) return 1;
    std::printf("bounded format contract ok\n");
    return 0;
}
