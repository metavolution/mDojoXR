#pragma once

// Canonical schema identifiers for the recorder-backed session artifact set.
//
// The outcome manifest is a commit receipt for independently written sidecars.
// Keeping those schema names in one tiny header prevents a writer revision from
// leaving the receipt pointing at an older artifact identity. This is metadata
// authority only; it deliberately does not centralize serialization policy.

namespace mdojo {

inline constexpr const char* kCombatSummarySchema = "mdojoxr.combatSummary.v9";
inline constexpr const char* kMovementSummarySchema = "mdojoxr.movementSummary.v3";
inline constexpr const char* kAchievementsSchema = "mdojoxr.achievements.v1";
inline constexpr const char* kSessionRunContextSchema = "mdojoxr.sessionRunContext.v28";
inline constexpr const char* kSessionOutcomeSchema = "mdojoxr.sessionOutcome.v24";

}  // namespace mdojo
