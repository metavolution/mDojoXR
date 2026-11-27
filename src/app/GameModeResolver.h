#pragma once

// Operator-policy adapter: collapse independent CLI flags into one GameMode.
// The rest of the runtime consumes the resolved value rather than repeating
// precedence rules or carrying raw mode-selection flags through hot paths.

#include <cstdio>

#include "app/AppOptions.h"
#include "app/GameMode.h"

namespace mdojo {

// Precedence only matters for an invalid combination. Report the conflict and
// make the fallback deterministic so diagnostics, construction, and review all
// agree on the same run identity.
inline GameMode resolveGameMode(const AppOptions& options, bool reportConflict = true) {
    if (reportConflict && options.metaImmortal && options.wellness) {
        std::fprintf(stderr,
            "[mdojoxr] --metaimmortal and --wellness are mutually exclusive; "
            "using --metaimmortal\n");
    }
    if (options.metaImmortal) return GameMode::MetaImmortal;
    if (options.wellness)     return GameMode::Wellness;
    return GameMode::Basic;
}

}  // namespace mdojo
