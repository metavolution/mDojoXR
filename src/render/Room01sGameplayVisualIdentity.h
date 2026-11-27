#pragma once

#include "render/DojoGameplayDraw.h"
#include "render/Room01sVisualIdentity.h"

namespace mdojo {

// Resource eligibility describes a generation, not whether a particular frame
// submitted visible pixels. Keep it aligned with the gameplay emitters' slices.
inline void applyRoom01sGameplayVisualIdentity(Room01sVisualIdentity& identity,
                                              const DojoGameplayDrawResources& resources,
                                              bool translucentEnabled) noexcept {
    const bool compact = resources.glowShape == Room01sGlowShape::Compact;
    identity.targetGlowRevision = translucentEnabled && resources.targetSlice().hasLocalGlow()
        ? (compact ? kRoom01sCompactTargetGlowRevision : kRoom01sTargetGlowRevision) : 0;
    identity.saberGlowRevision = translucentEnabled && resources.saberSlice().hasLocalGlow()
        ? (compact ? kRoom01sCompactSaberGlowRevision : kRoom01sSaberGlowRevision) : 0;
    identity.saberTrailEligible = translucentEnabled && resources.saberSlice().hasSaberTrail();
}

} // namespace mdojo
