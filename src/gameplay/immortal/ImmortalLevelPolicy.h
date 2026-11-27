#pragma once

// Boundary between operator spelling and stable campaign provenance.
// Aliases are normalized once; durable context stores the resolved identity.

#include <string>

#include "gameplay/immortal/ImmortalLevel.h"

namespace mdojo {

inline ImmortalLevel parseImmortalLevel(const std::string& level) {
    if (level == "2" || level == "buzzsaw")  return ImmortalLevel::Buzzsaw;
    if (level == "3" || level == "survival") return ImmortalLevel::Survival;
    return ImmortalLevel::Marksman;  // "1" and default
}

// `2` and `buzzsaw` construct the same rules, therefore they must persist the
// same provenance name rather than leaking CLI syntax into durable evidence.
inline const char* immortalLevelContextName(ImmortalLevel level) {
    switch (level) {
        case ImmortalLevel::Marksman: return "marksman";
        case ImmortalLevel::Buzzsaw: return "buzzsaw";
        case ImmortalLevel::Survival: return "survival";
    }
    return "marksman";
}

}  // namespace mdojo
