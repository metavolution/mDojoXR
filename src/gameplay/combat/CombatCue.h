#pragma once

// Compatibility forwarding header.
//
// Presentation cues are shared gameplay facts, so new code must include
// gameplay/PresentationCue.h and use PresentationCue. Keep this alias for
// downstream integrations that previously included the combat-local path;
// it adds no storage, conversion, or runtime branch.

#include "gameplay/PresentationCue.h"

namespace mdojo {

using CombatCue = PresentationCue;

}  // namespace mdojo
