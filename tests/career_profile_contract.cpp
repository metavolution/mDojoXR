#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <string>

#include "persistence/CareerProfile.h"
#include "persistence/CareerProfileWriter.h"

// Contract for the career profile (persistence/CareerProfile.h +
// CareerProfileWriter.h) -- the one sidecar that is read before it is
// written, accumulating across every session instead of describing just one:
//   - a fresh (missing-file) profile starts every counter at zero;
//   - merging sums the additive counters and only ever raises bestComboEver,
//     never lowers it;
//   - newBestCombo fires exactly when this run's bestCombo beats the prior
//     career best, not merely matches or trails it;
//   - achievementsEverMask accumulates (a badge earned once, in any past
//     session, stays set even in a run that doesn't re-earn it);
//   - the movement grade-bests (bestReachCoverage01 / bestHandSymmetry01 /
//     bestFlowSmoothness01 / bestSessionStars, derived through the shared
//     SessionGrade scorer) only ever rise, lastFocus carries the most recent
//     run's weakest pillar, and a pillar a run could not ASSESS (sub-score -1)
//     never deflates a hard-won best;
//   - the JSON sidecar round-trips through a real file on disk, and a
//     missing/corrupt/foreign-schema file degrades to a fresh profile
//     rather than a crash or garbage values.

namespace {

using mdojo::AchievementId;
using mdojo::AchievementSet;
using mdojo::CareerProfile;
using mdojo::loadCareerProfile;
using mdojo::mergeSessionIntoCareer;
using mdojo::MovementSummary;
using mdojo::SessionGrade;
using mdojo::SessionSummary;
using mdojo::writeCareerProfile;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

bool approx(float a, float b) { return std::fabs(a - b) < 1.0e-3f; }

// Build a MovementSummary carrying exactly the fields gradeSession reads, so a
// test can pin the career grade-bests against the real scorer's gates:
//   - reach is assessed only with enough observation evidence;
//   - symmetry is assessed only when rightM + leftM >= kSessionMinTravelM (2 m);
//   - smoothness is assessed only when flowSeconds >= kMinVerdictSeconds (5 s).
MovementSummary movementForGrade(float reach01, float rightM, float leftM,
                                 float asym, float flowSeconds, float smooth01) {
    MovementSummary m;
    m.reachEnvelopeCoverage01 = reach01;
    m.reachTrackedSeconds     = mdojo::ReachCoverage::kWarmupSeconds;
    m.reachEvidenceSufficient = true;
    m.rightHandTravelM        = rightM;
    m.leftHandTravelM         = leftM;
    m.travelAsymmetryIndex    = asym;
    m.flowSampleSeconds       = flowSeconds;
    m.flowEvidenceSufficient  = flowSeconds >= mdojo::FlowQuality::kMinVerdictSeconds;
    m.flowSmoothness01        = smooth01;
    m.handSymmetryEvidenceSufficient =
        (rightM + leftM) >= mdojo::MovementCoverage::kMinTravelForAsymmetryM;
    return m;
}

SessionSummary combatWith(uint32_t deflections, uint32_t kills, uint32_t offHandBlocks,
                           uint32_t bestCombo, double durationSeconds) {
    SessionSummary s;
    std::snprintf(s.mode, sizeof(s.mode), "basic");
    s.deflections     = deflections;
    s.dronesDestroyed = kills;
    s.offHandBlocks    = offHandBlocks;
    s.bestCombo        = bestCombo;
    s.durationSeconds  = durationSeconds;
    return s;
}

MovementSummary movementWith(uint32_t overhead, uint32_t low, uint32_t wide, uint32_t offHand) {
    MovementSummary m;
    m.overheadPrompts = overhead;
    m.lowGuardPrompts = low;
    m.sidewaysPrompts = wide;
    m.offHandPrompts  = offHand;
    return m;
}

bool checkFreshProfileStartsAtZero() {
    const CareerProfile fresh{};
    if (fresh.sessionsPlayed != 0) return fail("fresh profile should have 0 sessions");
    if (fresh.bestComboEver != 0) return fail("fresh profile should have 0 bestComboEver");
    if (fresh.focusEstablished) return fail("fresh profile must not invent a movement focus");
    if (fresh.achievementsEverMask != 0) return fail("fresh profile should have empty mask");
    return true;
}

bool checkMergeAccumulatesAndRaisesBest() {
    const CareerProfile prior{};  // first-ever session
    AchievementSet firstRunUnlocks;
    firstRunUnlocks.add(AchievementId::FirstBlood);

    const auto first = mergeSessionIntoCareer(
        prior, combatWith(2, 1, 0, 4, 30.0), movementWith(1, 0, 0, 0), firstRunUnlocks);
    if (first.profile.sessionsPlayed != 1) return fail("first merge should read sessionsPlayed=1");
    if (first.profile.totalDeflectionsEver != 2) return fail("expected totalDeflectionsEver=2");
    if (first.profile.bestComboEver != 4) return fail("expected bestComboEver=4 from first session");
    if (!first.newBestCombo) return fail("first-ever combo should count as a new career best");
    if (first.profile.achievementsEverMask != mdojo::achievementBit(AchievementId::FirstBlood)) {
        return fail("mask should contain only FirstBlood after the first session");
    }

    // Second session: lower combo (must NOT lower bestComboEver, must NOT
    // report newBestCombo), but deflections/kills still accumulate, and a
    // *different* achievement adds to (not replaces) the mask.
    AchievementSet secondRunUnlocks;
    secondRunUnlocks.add(AchievementId::ComboMaster);
    MovementSummary secondMovement = movementWith(0, 1, 0, 0);
    secondMovement.crossBodyPrompts = 2;
    secondMovement.handSymmetryPrompts = 3;
    secondMovement.jerkyPrompts = 4;
    const auto second = mergeSessionIntoCareer(
        first.profile, combatWith(3, 2, 1, 1, 45.0), secondMovement, secondRunUnlocks);
    if (second.profile.sessionsPlayed != 2) return fail("expected sessionsPlayed=2 after second merge");
    if (second.profile.totalDeflectionsEver != 5) return fail("expected totalDeflectionsEver=2+3=5");
    if (second.profile.totalDronesDestroyed != 3) return fail("expected totalDronesDestroyed=1+2=3");
    if (second.profile.totalOffHandBlocks != 1) return fail("expected totalOffHandBlocks=1");
    if (second.profile.bestComboEver != 4) return fail("a lower combo must not lower bestComboEver");
    if (second.newBestCombo) return fail("a lower combo must not report newBestCombo");
    if (second.profile.totalPromptsEver != 11) {
        return fail("totalPromptsEver omitted one or more current movement prompt families");
    }
    const uint32_t expectedMask =
        mdojo::achievementBit(AchievementId::FirstBlood) | mdojo::achievementBit(AchievementId::ComboMaster);
    if (second.profile.achievementsEverMask != expectedMask) {
        return fail("mask should accumulate FirstBlood and ComboMaster, not replace one with the other");
    }

    // Third session: a strictly higher combo -- must raise bestComboEver and
    // report newBestCombo again.
    const auto third = mergeSessionIntoCareer(
        second.profile, combatWith(0, 0, 0, 9, 10.0), MovementSummary{}, AchievementSet{});
    if (third.profile.bestComboEver != 9) return fail("expected bestComboEver to rise to 9");
    if (!third.newBestCombo) return fail("a strictly higher combo should report newBestCombo");
    if (third.profile.achievementsEverMask != expectedMask) {
        return fail("a run with no new achievements must not shrink the accumulated mask");
    }
    return true;
}

bool checkMonotonicCountersSaturateInsteadOfWrapping() {
    constexpr uint32_t kMax = std::numeric_limits<uint32_t>::max();
    CareerProfile prior{};
    prior.sessionsPlayed       = kMax;
    prior.totalDeflectionsEver = kMax - 1;
    prior.totalDronesDestroyed = kMax - 1;
    prior.totalOffHandBlocks   = kMax - 1;
    prior.totalPromptsEver     = kMax - 1;
    prior.totalHoldsCompleted  = kMax - 1;

    SessionSummary combat = combatWith(8, 7, 6, 0, 1.0);
    combat.holdsCompleted = 5;
    const auto merged = mergeSessionIntoCareer(
        prior, combat, movementWith(4, 3, 2, 1), AchievementSet{});

    if (merged.profile.sessionsPlayed != kMax ||
        merged.profile.totalDeflectionsEver != kMax ||
        merged.profile.totalDronesDestroyed != kMax ||
        merged.profile.totalOffHandBlocks != kMax ||
        merged.profile.totalPromptsEver != kMax ||
        merged.profile.totalHoldsCompleted != kMax) {
        return fail("career aggregate counters wrapped instead of saturating");
    }
    if (mdojo::saturatingCareerAdd(kMax - 2, 1) != kMax - 1) {
        return fail("career saturation helper changed ordinary addition");
    }
    return true;
}

bool checkJsonRoundTripsThroughRealFile() {
    const std::string path = "/tmp/mdojoxr_career_profile_contract.json";
    std::filesystem::remove(path);

    AchievementSet unlocks;
    unlocks.add(AchievementId::Guardian);
    CareerProfile profile{};
    profile.sessionsPlayed          = 4;
    profile.totalPlaySeconds        = 61.5;
    profile.totalDeflectionsEver    = 4;
    profile.totalDronesDestroyed    = 3;
    profile.totalOffHandBlocks      = 5;
    profile.bestComboEver           = 7;
    profile.totalPromptsEver        = 6;
    profile.movementDerivationRevision = mdojo::kMovementDerivationRevision;
    profile.bestReachCoverage01     = 0.78f;
    profile.bestHandSymmetry01      = 0.91f;
    profile.bestFlowSmoothness01    = 0.84f;
    profile.bestSessionStars        = 4;
    profile.totalHoldsCompleted     = 12;
    profile.lastFocus               = static_cast<uint8_t>(SessionGrade::Focus::Symmetry);
    profile.focusEstablished        = true;
    profile.focusIntensity01        = 0.37f;
    profile.focusCandidate          = static_cast<uint8_t>(SessionGrade::Focus::Smoothness);
    profile.focusCandidateStreak    = 1;
    profile.achievementsEverMask    = mdojo::achievementBit(AchievementId::Guardian);

    if (!writeCareerProfile(path, profile)) return fail("writeCareerProfile failed");

    const CareerProfile loaded = loadCareerProfile(path);
    std::filesystem::remove(path);

    if (loaded.sessionsPlayed != profile.sessionsPlayed) return fail("sessionsPlayed did not round-trip");
    if (loaded.totalDeflectionsEver != profile.totalDeflectionsEver) {
        return fail("totalDeflectionsEver did not round-trip");
    }
    if (loaded.totalDronesDestroyed != profile.totalDronesDestroyed) {
        return fail("totalDronesDestroyed did not round-trip");
    }
    if (loaded.totalOffHandBlocks != profile.totalOffHandBlocks) {
        return fail("totalOffHandBlocks did not round-trip");
    }
    if (loaded.bestComboEver != profile.bestComboEver) return fail("bestComboEver did not round-trip");
    if (loaded.totalPromptsEver != profile.totalPromptsEver) return fail("totalPromptsEver did not round-trip");
    if (!approx(loaded.bestReachCoverage01, profile.bestReachCoverage01) ||
        !approx(loaded.bestHandSymmetry01, profile.bestHandSymmetry01) ||
        !approx(loaded.bestFlowSmoothness01, profile.bestFlowSmoothness01)) {
        return fail("movement-pillar career bests did not round-trip");
    }
    if (loaded.movementDerivationRevision != profile.movementDerivationRevision ||
        loaded.bestSessionStars != profile.bestSessionStars ||
        loaded.totalHoldsCompleted != profile.totalHoldsCompleted ||
        loaded.lastFocus != profile.lastFocus ||
        loaded.focusEstablished != profile.focusEstablished ||
        !approx(loaded.focusIntensity01, profile.focusIntensity01) ||
        loaded.focusCandidate != profile.focusCandidate ||
        loaded.focusCandidateStreak != profile.focusCandidateStreak) {
        return fail("career progression/focus-hysteresis fields did not round-trip");
    }
    if (loaded.achievementsEverMask != profile.achievementsEverMask) {
        return fail("achievementsEverMask did not round-trip");
    }
    if (loaded.totalPlaySeconds < 61.49 || loaded.totalPlaySeconds > 61.51) {
        return fail("totalPlaySeconds did not round-trip within tolerance");
    }
    return true;
}

bool checkLegacyV1ProfileDefaultsNewProgressionFields() {
    const std::string path = "/tmp/mdojoxr_career_profile_legacy.json";
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) return fail("could not write legacy career fixture");
        std::fputs(
            "{\n"
            "  \"schema\": \"mdojoxr.career.v1\",\n"
            "  \"sessionsPlayed\": 2,\n"
            "  \"bestComboEver\": 6\n"
            "}\n", f);
        std::fclose(f);
    }

    const CareerProfile legacy = loadCareerProfile(path);
    std::filesystem::remove(path);
    if (legacy.sessionsPlayed != 2 || legacy.bestComboEver != 6) {
        return fail("legacy v1 profile did not retain its existing fields");
    }
    if (legacy.bestReachCoverage01 != 0.0f || legacy.bestHandSymmetry01 != 0.0f ||
        legacy.bestFlowSmoothness01 != 0.0f || legacy.bestSessionStars != 0 ||
        legacy.totalHoldsCompleted != 0 || legacy.lastFocus != 0 || legacy.focusEstablished) {
        return fail("legacy v1 profile did not default absent progression fields");
    }
    return true;
}

bool checkFocusEstablishmentAndConfidenceHysteresis() {
    CareerProfile unassessed;
    unassessed.sessionsPlayed = 3;
    unassessed.focusEstablished = false;

    // Completed-but-unassessed history must not delay the first trustworthy
    // movement verdict. A reach-only observed weakness seeds the active thread
    // immediately because there is no prior evidence-backed focus to switch
    // away from.
    MovementSummary firstEvidence = movementForGrade(0.40f, 0.4f, 0.3f, 0.0f, 0.0f, 0.0f);
    firstEvidence.handSymmetryEvidenceSufficient = false;
    firstEvidence.flowEvidenceSufficient = false;
    const auto seeded = mergeSessionIntoCareer(
        unassessed, combatWith(0, 0, 0, 0, 20.0), firstEvidence, AchievementSet{});
    if (!seeded.profile.focusEstablished ||
        seeded.profile.lastFocus != static_cast<uint8_t>(SessionGrade::Focus::ReachCoverage) ||
        seeded.profile.focusCandidateStreak != 0) {
        return fail("first trustworthy focus should seed directly after unassessed sessions");
    }

    // Near-tied focused pillars are not enough to stage a cross-session switch.
    // Smoothness is the per-run weakest pillar here, but only four points below
    // the active reach pillar -- inside kFocusSwitchMargin01.
    MovementSummary nearTie = movementForGrade(0.50f, 2.0f, 2.0f, 0.0f, 10.0f, 0.46f);
    const auto stable = mergeSessionIntoCareer(
        seeded.profile, combatWith(0, 0, 0, 0, 20.0), nearTie, AchievementSet{});
    if (stable.profile.lastFocus != seeded.profile.lastFocus ||
        stable.profile.focusCandidateStreak != 0) {
        return fail("near-tie pillar noise should not stage a focus switch");
    }

    // A materially worse alternative does stage, and the same independently
    // supported gap on the next eligible run confirms the switch.
    MovementSummary clearGap = movementForGrade(0.60f, 2.0f, 2.0f, 0.0f, 10.0f, 0.30f);
    const auto staged = mergeSessionIntoCareer(
        stable.profile, combatWith(0, 0, 0, 0, 20.0), clearGap, AchievementSet{});
    if (staged.profile.focusCandidate != static_cast<uint8_t>(SessionGrade::Focus::Smoothness) ||
        staged.profile.focusCandidateStreak != 1 ||
        staged.profile.lastFocus != stable.profile.lastFocus) {
        return fail("clear alternative weakness should stage one confirmation candidate");
    }
    const auto switched = mergeSessionIntoCareer(
        staged.profile, combatWith(0, 0, 0, 0, 20.0), clearGap, AchievementSet{});
    if (switched.profile.lastFocus != static_cast<uint8_t>(SessionGrade::Focus::Smoothness) ||
        switched.profile.focusCandidateStreak != 0) {
        return fail("repeated clear weakness should confirm the focus switch");
    }
    return true;
}

bool checkMovementDerivationCohortBoundary() {
    CareerProfile prior;
    prior.sessionsPlayed = 8;
    prior.movementDerivationRevision = mdojo::kMovementDerivationRevision + 9;
    prior.bestReachCoverage01 = 0.95f;
    prior.bestHandSymmetry01 = 0.94f;
    prior.bestFlowSmoothness01 = 0.93f;
    prior.bestSessionStars = 5;
    prior.lastFocus = static_cast<uint8_t>(SessionGrade::Focus::Symmetry);
    prior.focusEstablished = true;
    prior.focusIntensity01 = 0.6f;
    prior.focusCandidate = static_cast<uint8_t>(SessionGrade::Focus::Smoothness);
    prior.focusCandidateStreak = 1;

    // An under-observed current-revision run is not enough evidence to throw
    // away the old cohort. The runtime should continue to quarantine it from
    // planning, but persistence preserves it until a replacement cohort can
    // actually be seeded.
    MovementSummary unassessed;
    const auto held = mergeSessionIntoCareer(
        prior, combatWith(0, 0, 0, 0, 4.0), unassessed, AchievementSet{});
    if (held.profile.movementDerivationRevision != prior.movementDerivationRevision ||
        !approx(held.profile.bestReachCoverage01, prior.bestReachCoverage01) ||
        held.profile.lastFocus != prior.lastFocus || !held.profile.focusEstablished ||
        !approx(held.profile.focusIntensity01, prior.focusIntensity01)) {
        return fail("under-observed run should preserve the prior movement derivation cohort");
    }

    // The first trustworthy sample under the current semantics starts a new
    // comparable cohort. Old movement bests/focus are not compared with the
    // new algorithm; lifetime counters remain outside this reset.
    MovementSummary fresh = movementForGrade(0.45f, 0.4f, 0.3f, 0.0f, 0.0f, 0.0f);
    fresh.handSymmetryEvidenceSufficient = false;
    fresh.flowEvidenceSufficient = false;
    const auto reset = mergeSessionIntoCareer(
        held.profile, combatWith(0, 0, 0, 0, 20.0), fresh, AchievementSet{});
    if (reset.profile.movementDerivationRevision != mdojo::kMovementDerivationRevision ||
        !approx(reset.profile.bestReachCoverage01, 0.45f) ||
        !approx(reset.profile.bestHandSymmetry01, 0.0f) ||
        !approx(reset.profile.bestFlowSmoothness01, 0.0f) ||
        reset.profile.bestSessionStars != 0) {
        return fail("first current-revision evidence should seed fresh movement bests");
    }
    if (!reset.profile.focusEstablished ||
        reset.profile.lastFocus != static_cast<uint8_t>(SessionGrade::Focus::ReachCoverage) ||
        !approx(reset.profile.focusIntensity01, 0.55f) ||
        reset.profile.focusCandidateStreak != 0) {
        return fail("new derivation cohort should seed focus from current evidence only");
    }
    return true;
}

bool checkMissingAndCorruptFilesYieldFreshProfile() {
    const CareerProfile missing = loadCareerProfile("/tmp/mdojoxr_career_profile_does_not_exist.json");
    if (missing.sessionsPlayed != 0 || missing.bestComboEver != 0) {
        return fail("a missing career file should load as a fresh profile");
    }

    const std::string corruptPath = "/tmp/mdojoxr_career_profile_corrupt.json";
    {
        std::FILE* f = std::fopen(corruptPath.c_str(), "wb");
        if (!f) return fail("could not write corrupt career fixture");
        std::fputs("{ \"schema\": \"some.other.schema.v1\", \"sessionsPlayed\": 999 }", f);
        std::fclose(f);
    }
    const CareerProfile corrupt = loadCareerProfile(corruptPath);
    std::filesystem::remove(corruptPath);
    if (corrupt.sessionsPlayed != 0) {
        return fail("a foreign-schema file must not be adopted as a career profile");
    }
    return true;
}

bool checkFirstUnlockMaskFlagsOnlyCareerFirsts() {
    // Prior career already owns FirstBlood. A run unlocking FirstBlood again
    // plus ComboMaster and Guardian for the first time must flag exactly the
    // two career-firsts -- re-earning an owned badge is not news.
    CareerProfile prior{};
    prior.achievementsEverMask = mdojo::achievementBit(AchievementId::FirstBlood);

    AchievementSet unlocks;
    unlocks.add(AchievementId::FirstBlood);
    unlocks.add(AchievementId::ComboMaster);
    unlocks.add(AchievementId::Guardian);

    const auto merged = mergeSessionIntoCareer(
        prior, combatWith(1, 0, 3, 5, 20.0), MovementSummary{}, unlocks);
    const uint32_t expectedFirsts = mdojo::achievementBit(AchievementId::ComboMaster) |
                                    mdojo::achievementBit(AchievementId::Guardian);
    if (merged.firstUnlockedMask != expectedFirsts) {
        return fail("firstUnlockedMask should carry exactly the never-before-earned bits");
    }
    if (merged.profile.achievementsEverMask != (prior.achievementsEverMask | expectedFirsts)) {
        return fail("ever-mask should accumulate the career-firsts on top of the prior mask");
    }

    // A quiet run (no unlocks) and a pure-repeat run must both flag nothing.
    const auto quiet = mergeSessionIntoCareer(
        merged.profile, combatWith(0, 0, 0, 0, 5.0), MovementSummary{}, AchievementSet{});
    if (quiet.firstUnlockedMask != 0) return fail("a run with no unlocks flagged a career first");
    AchievementSet repeat;
    repeat.add(AchievementId::Guardian);
    const auto repeated = mergeSessionIntoCareer(
        quiet.profile, combatWith(0, 0, 3, 0, 5.0), MovementSummary{}, repeat);
    if (repeated.firstUnlockedMask != 0) {
        return fail("re-earning an already-owned achievement flagged a career first");
    }
    if (repeated.profile.achievementsEverMask != merged.profile.achievementsEverMask) {
        return fail("repeat/quiet runs must not change the accumulated ever-mask");
    }
    return true;
}

// The movement grade-bests are the wellness/movement counterpart to
bool checkMalformedFieldsFallBackIndividually() {
    const std::string path = "/tmp/mdojoxr_career_profile_malformed_fields.json";
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) return fail("could not write malformed career fixture");
        std::fputs(
            "{\n"
            "  \"schema\": \"mdojoxr.career.v1\",\n"
            "  \"sessionsPlayed\": 2,\n"
            "  \"totalPlaySeconds\": -1,\n"
            "  \"totalDeflectionsEver\": 4oops,\n"
            "  \"bestReachCoverage01\": 1.2,\n"
            "  \"bestSessionStars\": 6,\n"
            "  \"lastFocus\": 200,\n"
            "  \"achievementsEverMask\": 4294967296\n"
            "}\n", f);
        std::fclose(f);
    }

    const CareerProfile profile = loadCareerProfile(path);
    std::filesystem::remove(path);
    if (profile.sessionsPlayed != 2 || profile.lastFocus != 200) {
        return fail("valid career fields did not survive malformed siblings");
    }
    if (profile.totalPlaySeconds != 0.0 || profile.totalDeflectionsEver != 0 ||
        profile.bestReachCoverage01 != 0.0f || profile.bestSessionStars != 0 ||
        profile.achievementsEverMask != 0) {
        return fail("malformed career fields did not fall back safely");
    }
    return true;
}

// bestComboEver: derived through the one shared SessionGrade scorer, they must
// rise monotonically, carry the most-recent focus, and be fault-tolerant to a
// run whose pillar goes unassessed (sub-score -1). None of this was pinned
// before -- mergeSessionIntoCareer grew a whole grade-bests family untested.
bool checkGradeBestsRaiseCarryAndNeverDeflate() {
    // A high reach-only score is provisional: it may advance the independently
    // assessed reach record, but must not claim the career's aggregate best
    // grade before symmetry and smoothness have trustworthy evidence.
    const auto provisional = mergeSessionIntoCareer(
        CareerProfile{}, combatWith(0, 0, 0, 0, 3.0),
        movementForGrade(0.95f, 0.5f, 0.4f, 0.0f, 2.0f, 0.0f), AchievementSet{});
    if (!approx(provisional.profile.bestReachCoverage01, 0.95f)) {
        return fail("a provisional assessed reach result should still raise its pillar best");
    }
    if (provisional.profile.bestSessionStars != 0 || provisional.newBestGrade) {
        return fail("a provisional reach-only grade must not set the career aggregate best");
    }

    // A strong, well-rounded session raises every movement best from a fresh
    // (zero) profile and grades Balanced (every assessed pillar clears 0.80).
    const auto strong = mergeSessionIntoCareer(
        CareerProfile{}, combatWith(0, 0, 0, 0, 60.0),
        movementForGrade(0.95f, 3.0f, 2.9f, 0.02f, 10.0f, 0.95f), AchievementSet{});
    if (!approx(strong.profile.bestReachCoverage01, 0.95f)) return fail("strong reach best not raised from fresh");
    if (!approx(strong.profile.bestHandSymmetry01, 0.98f)) return fail("strong symmetry best not raised from fresh");
    if (!approx(strong.profile.bestFlowSmoothness01, 0.95f)) return fail("strong smoothness best not raised from fresh");
    if (strong.profile.bestSessionStars != 5) return fail("a near-perfect session should record a 5-star best");
    if (!strong.newBestGrade) return fail("the first graded session should report newBestGrade");
    if (strong.profile.lastFocus != static_cast<uint8_t>(SessionGrade::Focus::Balanced)) {
        return fail("a well-rounded strong session's focus should be Balanced");
    }

    // A strictly weaker session must lower NONE of the bests and must not
    // immediately flip the cross-session training thread. Its weakest pillar
    // (smoothness) becomes a one-run candidate first.
    const auto weak = mergeSessionIntoCareer(
        strong.profile, combatWith(0, 0, 0, 0, 60.0),
        movementForGrade(0.60f, 2.0f, 1.9f, 0.05f, 10.0f, 0.30f), AchievementSet{});
    if (!approx(weak.profile.bestReachCoverage01, 0.95f)) return fail("a weaker reach must not lower the reach best");
    if (!approx(weak.profile.bestHandSymmetry01, 0.98f)) return fail("a weaker symmetry must not lower the symmetry best");
    if (!approx(weak.profile.bestFlowSmoothness01, 0.95f)) return fail("a weaker smoothness must not lower the smoothness best");
    if (weak.profile.bestSessionStars != 5) return fail("a lower star tier must not lower bestSessionStars");
    if (weak.newBestGrade) return fail("a lower star tier must not report newBestGrade");
    if (weak.profile.lastFocus != static_cast<uint8_t>(SessionGrade::Focus::Balanced) ||
        weak.profile.focusCandidate != static_cast<uint8_t>(SessionGrade::Focus::Smoothness) ||
        weak.profile.focusCandidateStreak != 1) {
        return fail("one alternative verdict should stage, not immediately replace, the active focus");
    }

    // The same evidence-backed alternative on the next eligible run confirms
    // the switch and clears pending state.
    const auto confirmed = mergeSessionIntoCareer(
        weak.profile, combatWith(0, 0, 0, 0, 60.0),
        movementForGrade(0.62f, 2.0f, 1.9f, 0.05f, 10.0f, 0.32f), AchievementSet{});
    if (confirmed.profile.lastFocus != static_cast<uint8_t>(SessionGrade::Focus::Smoothness) ||
        confirmed.profile.focusCandidateStreak != 0) {
        return fail("a repeated alternative verdict should confirm the focus switch");
    }

    // An under-observed run has no trustworthy pillar. Missing evidence must
    // neither deflate career bests nor overwrite the previously earned focus.
    MovementSummary idleMovement =
        movementForGrade(0.0f, 0.5f, 0.4f, 0.0f, 2.0f, 0.0f);
    idleMovement.reachTrackedSeconds = 2.0f;
    idleMovement.reachEvidenceSufficient = false;
    const auto idle = mergeSessionIntoCareer(
        confirmed.profile, combatWith(0, 0, 0, 0, 3.0), idleMovement, AchievementSet{});
    if (!approx(idle.profile.bestHandSymmetry01, 0.98f)) {
        return fail("an unassessed symmetry pillar (-1) must never deflate the symmetry best");
    }
    if (!approx(idle.profile.bestFlowSmoothness01, 0.95f)) {
        return fail("an unassessed smoothness pillar (-1) must never deflate the smoothness best");
    }
    if (!approx(idle.profile.bestReachCoverage01, 0.95f)) {
        return fail("an unassessed reach must not lower the reach best");
    }
    if (idle.profile.lastFocus != confirmed.profile.lastFocus ||
        idle.profile.focusCandidate != confirmed.profile.focusCandidate ||
        idle.profile.focusCandidateStreak != confirmed.profile.focusCandidateStreak) {
        return fail("a no-evidence run must preserve the prior training focus state");
    }
    return true;
}

// Even from a fresh (0.0) profile, an unassessed pillar's -1 sub-score must not
// be adopted as a "best" -- that would persist a negative career best.
bool checkUnassessedPillarNeverWritesNegativeBest() {
    MovementSummary idleFirstMovement =
        movementForGrade(0.10f, 0.2f, 0.1f, 0.0f, 1.0f, 0.0f);
    idleFirstMovement.reachTrackedSeconds = 1.0f;
    idleFirstMovement.reachEvidenceSufficient = false;
    const auto idleFirst = mergeSessionIntoCareer(
        CareerProfile{}, combatWith(0, 0, 0, 0, 3.0),
        idleFirstMovement, AchievementSet{});
    if (idleFirst.profile.bestHandSymmetry01 < 0.0f) return fail("symmetry best went negative from an unassessed pillar");
    if (idleFirst.profile.bestFlowSmoothness01 < 0.0f) return fail("smoothness best went negative from an unassessed pillar");
    if (!approx(idleFirst.profile.bestHandSymmetry01, 0.0f)) return fail("unassessed symmetry should leave the fresh 0.0 best");
    if (!approx(idleFirst.profile.bestFlowSmoothness01, 0.0f)) return fail("unassessed smoothness should leave the fresh 0.0 best");
    if (!approx(idleFirst.profile.bestReachCoverage01, 0.0f)) return fail("unassessed reach should leave the fresh 0.0 best");
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkFreshProfileStartsAtZero() && ok;
    ok = checkMergeAccumulatesAndRaisesBest() && ok;
    ok = checkMonotonicCountersSaturateInsteadOfWrapping() && ok;
    ok = checkFocusEstablishmentAndConfidenceHysteresis() && ok;
    ok = checkMovementDerivationCohortBoundary() && ok;
    ok = checkGradeBestsRaiseCarryAndNeverDeflate() && ok;
    ok = checkUnassessedPillarNeverWritesNegativeBest() && ok;
    ok = checkFirstUnlockMaskFlagsOnlyCareerFirsts() && ok;
    ok = checkJsonRoundTripsThroughRealFile() && ok;
    ok = checkLegacyV1ProfileDefaultsNewProgressionFields() && ok;
    ok = checkMissingAndCorruptFilesYieldFreshProfile() && ok;
    ok = checkMalformedFieldsFallBackIndividually() && ok;
    if (!ok) return 1;
    std::printf("career profile contract ok\n");
    return 0;
}
