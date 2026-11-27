#pragma once

// Semantic identity for gameplay/rule interpretation of canonical tracking.
// Raw .mdojoxr frames are evidence; combat/session outcomes are derived facts.
// Bump this revision only when identical canonical input can legitimately
// produce a different gameplay result under the current rules.

#include <cstdint>

namespace mdojo {

// v27: global right-stick smooth turn increases from 45 to 90 degrees/s.
// Raw tracking is unchanged; world-space gameplay interpretation is distinct.
inline constexpr uint32_t kGameplayDerivationRevision = 27;
inline constexpr const char* kGameplayDerivationRevisionName =
    "mdojoxr.gameplayDerivation.v27";

}  // namespace mdojo
