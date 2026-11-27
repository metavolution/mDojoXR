// mgfx/src/scene/AssetCapabilityGate.cpp — see header for design.
//
// Iterates kCapabilityFields, finds under-claims (loader extracted a
// feature it didn't statically claim), emits one LOG_WARN per finding.

#include "mgfx/scene/AssetCapabilityReport.h"
#include "mgfx/core/Log.h"

namespace mgfx::scene {

std::size_t AssetCapabilityGate::check(std::string_view loaderName,
                                        std::string_view assetPath,
                                        const AssetCapabilityReport& staticCaps,
                                        const AssetCapabilityReport& extractedCaps)
{
    std::size_t underClaims = 0;
    for (const auto& entry : kCapabilityFields) {
        const bool extracted = extractedCaps.*(entry.field);
        const bool claimed   = staticCaps.*(entry.field);
        // Drift signal: file proves the loader can do it, manifest says it can't.
        if (extracted && !claimed) {
            log::warn("CAPABILITY",
                      "%.*s under-claimed '%.*s' for %.*s — extractor exists but staticCapabilities() returns false",
                      static_cast<int>(loaderName.size()), loaderName.data(),
                      static_cast<int>(entry.name.size()), entry.name.data(),
                      static_cast<int>(assetPath.size()),  assetPath.data());
            ++underClaims;
        }
    }
    return underClaims;
}

}  // namespace mgfx::scene
