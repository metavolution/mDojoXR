#pragma once

// Compatibility vocabulary retained for code written during the first replay-
// provenance slice. New architecture documentation calls the fact what it is:
// verified replay *evidence* identity, not a second recording owner.

#include "tracking/ReplayEvidenceIdentity.h"

namespace mdojo {
using ReplayRecordingIdentity = ReplayEvidenceIdentity;
}  // namespace mdojo
