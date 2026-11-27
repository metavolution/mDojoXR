#pragma once

// DojoHudDraw — the mGFX-facing half of the desktop HUD. Pure composition
// lives in DojoHudComposition.h; this adapter owns only draw submission.

#include <cstddef>

#include "mgfx/Engine.h"
#include "render/DojoHudComposition.h"

namespace mdojo {

inline DojoHudNoticeAdmission drawDojoHud(
    mgfx::Drawable& draw, const DojoHudCompositionInput& input) {
    const DojoHudComposition composition = composeDojoHud(input);
    for (std::size_t i = 0; i < composition.layout.count; ++i) {
        const HudLine& line = composition.layout.lines[i];
        draw.drawText(line.text, line.anchorPx, line.pxSize, line.color);
    }
    return composition.noticeAdmission;
}

}  // namespace mdojo
